// Navigation for the v536 patrol controllers. A reach spec is directed.
// Keep the script's RouteCache in travel order, separate from the open list.
#include "frame_timers.h"
#include "me_helicopter.h"
#include "me_ai.h"
#include "me_navigation.h"
#include "me_trace.h"
#include "me_parkour.h"
#include "me_sp01.h"
#include "me_path_fields.h"
#include "me_bot_motion.h"
#include "movement.h"
#include "natives_engine.h"
#include "player.h"

#include "actor_collision.h"
#include "field_row.h"
#include "particle_source.h"
#include "ue_math.h"
#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <optional>
#include <queue>
#include <stdexcept>

namespace amr {
bool travel_slow = std::getenv("ME_TRAVEL_SLOW") != nullptr;
bool search_slow = std::getenv("ME_SEARCH_SLOW") != nullptr;
bool sight_points_slow = std::getenv("ME_SIGHT_POINTS_SLOW") != nullptr;
bool node_walk_off = std::getenv("ME_NODE_WALK_OFF") != nullptr;
bool gaze_walk_off = std::getenv("ME_GAZE_WALK_OFF") != nullptr;  // the walk before he could keep his heading

bool me_world_between(Object* source, Vec3 from, Vec3 to, uint32_t flags) {
    if (!sight_points_slow) return me_trace::world_blocks(source, from, to, flags, RayPurpose::Visibility);
    SweepHit hit;
    return me_trace::world_ray(source, from, to, flags, hit);
}

namespace {

using path::reach_spec;
using path::endpoint;

constexpr int kBlocked = 10000000;
constexpr float kUnitsPerDegree = 182.044449f;  // at 01B0C864, not quite 65536 / 360
int integer(World& w, Object* o, const char* field) {
    auto* p = w.prop_of(o, field);
    int32_t n = 0;
    if (p && p->pk == PropKind::Int && o->props) std::memcpy(&n, o->props + p->offset, sizeof n);
    return n;
}
void set_int(World& w, Object* o, const char* field, int32_t value) {
    auto* p = w.prop_of(o, field);
    if (p && p->pk == PropKind::Int && o->props) std::memcpy(o->props + p->offset, &value, sizeof value);
}

ScriptArray& object_array(World& w, Object* o, const char* field) {
    auto* p = w.prop_of(o, field);
    if (!p || p->pk != PropKind::Array || !prop_inner(p) ||
        prop_element_stride(prop_inner(p)) != sizeof(Object*))
        throw VmError{std::string("invalid navigation array ") + field};
    return *reinterpret_cast<ScriptArray*>(o->props + p->offset);
}

// What the test of a running move reads and writes on each tick. The enumerators have the names of the fields.
// The first ones are read by nearly every test, the last ones seldom.
#define ME_BODY_FIELDS(X) X(MaxStepHeight, Float) X(DestinationOffset, Float) X(Controller, Object) X(bIsWalking, Bool) \
    X(bIsSlowWalking, Bool) X(AnimationWalkSpeed, Float) X(AnimationRunSpeed, Float) X(StandToWalk, Float) X(WalkToRun, Float) \
    X(RunToWalk, Float) X(Velocity, Struct) X(Acceleration, Struct) X(MovementState, Byte) X(SavedRotationTime, Float) \
    X(DirectionOfMovement, Struct) X(Rotation, Struct) X(DeltaRotation, Int) X(MaxRotationSpeed, Int) \
    X(DiffForMaxRotationSpeed, Int) X(MinRotationAcceleration, Int) X(MaxRotationAcceleration, Int) \
    X(RotationSpeedDiffForMaxAcceleration, Int) X(TurnFrictionTweak, Int) X(CurrentRotationSpeed, Int) \
    X(DesiredRotation, Struct) X(LegRotation, Int) X(Anchor, Object) X(bRunPastNode, Bool) X(VelocityMagnitude2D, Float) \
    X(MaxLookAhead, Int) X(CurrentWalkingState, Byte) X(Location, Struct) X(bCanDoTakedownMoves, Bool) \
    X(bAIIgnoreMoveInput, Bool) X(Physics, Byte) X(ThisTick, Float) X(aimPos, Struct) X(MaxJumpHeight, Float) \
    X(MeleeRange, Float) X(WalkableFloorZ, Float) X(StartedRunningTimeStamp, Float) X(VelocityMagnitude, Float) \
    X(AllowedYawError, Int) X(bHasStoppedAtFinalGoal, Bool) X(AvgPhysicsTime, Float)
#define ME_BRAIN_FIELDS(X) X(bUseMomentum, Bool) X(PawnFocus, Object) X(bFirstDestination, Bool) X(CurrentPath, Object) \
    X(bFirstMoveTowards, Bool) X(MoveGoal, Object) X(bIsWalkingToNode, Bool) X(MoveTarget, Object) X(IsMovingToCover, Bool) \
    X(HaltAfterMoveToGoal, Bool) X(bWaitForRotation, Bool) X(bMoveJustFinished, Bool) X(bLandingDone, Bool) \
    X(bClearFirstMoveTowards, Bool) X(bAdjusting, Bool) X(MoveTimer, Float) X(bPreparingMove, Bool) X(Pawn, Object) \
    X(Destination, Struct) X(RouteCache, Array) X(StartingLocation, Struct) X(OldMoveTarget, Object) X(MovePoint, Struct) \
    X(bSkipReachableTest, Bool) X(bForceMoveTowardToReturn, Bool) X(bStopMoveToGoal, Bool) X(AdjustLoc, Struct) \
    X(myPawn, Object)
#define ME_NODE_FIELDS(X) X(bIsSkippable, Bool) X(bNeedsVelocityToTrigger, Bool) X(bIsSpecialMove, Bool) X(Location, Struct)
#define ME_PLACE_FIELDS(X) X(Location, Struct)
#define ME_LINK_FIELDS(X) X(CollisionRadius, Int) X(reachFlags, Int)
#define ME_NAME(field, kind) field,
#define ME_WANT(field, kind) FieldWant{#field, PropKind::kind},
#define ME_ROWS(space, list) \
    namespace space { enum { list(ME_NAME) Count }; FieldRows<Count> rows{{{list(ME_WANT)}}}; }
ME_ROWS(body, ME_BODY_FIELDS)
ME_ROWS(brain, ME_BRAIN_FIELDS)
ME_ROWS(node, ME_NODE_FIELDS)
ME_ROWS(spot, ME_PLACE_FIELDS)
ME_ROWS(link, ME_LINK_FIELDS)
#undef ME_ROWS
#undef ME_WANT
#undef ME_NAME

FieldView<body::Count> body_of(World& w, Object* pawn) { return {body::rows, w, pawn, move_test_slow}; }
FieldView<brain::Count> brain_of(World& w, Object* bot) { return {brain::rows, w, bot, move_test_slow}; }
FieldView<node::Count> node_of(World& w, Object* o) { return {node::rows, w, o, move_test_slow}; }
FieldView<link::Count> link_of(World& w, Object* o) { return {link::rows, w, o, move_test_slow}; }
// Whether an object is of a type, with the answer for the last class kept.
struct KindTest {
    const char* type;
    const Class* cls = nullptr;
    uint64_t generation = 0;
    bool yes = false;
    explicit KindTest(const char* name) : type(name) {}

    bool operator()(const Object* o) {
        if (move_test_slow || !o) return apt::is_a(o, type);
        if (cls != o->cls || generation != class_generation()) {
            yes = apt::is_a(o, type);
            cls = o->cls;
            generation = class_generation();
        }
        return yes;
    }
};
KindTest is_node("NavigationPoint"), is_pawn("Pawn"), is_move_node("TdMoveNode"), is_heave_node("TdMoveNode_GrabHeave");

Vec3 place_of(World& w, Object* o) { return FieldView(spot::rows, w, o, move_test_slow).place(spot::Location); }

float distance(Vec3 a, Vec3 b) {
    const float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z;
    return std::sqrt(x*x + y*y + z*z);
}
// With the wide sum of the PC.
float exact_length(Vec3 v) { return float(std::sqrt((double(v.y)*v.y + double(v.z)*v.z) + double(v.x)*v.x)); }
float distance_xy(Vec3 a, Vec3 b) {
    const float x = b.x - a.x, y = b.y - a.y;
    return std::sqrt(x*x + y*y);
}
Vec3 direction(Vec3 a, Vec3 b) {
    float len = distance_xy(a, b);
    return len > .0001f ? Vec3{(b.x-a.x)/len, (b.y-a.y)/len, 0.f} : Vec3{};
}

// UNavigationPoint::Occupy and Unoccupy (00EB9880 / 00EB53D0).
// The engine keeps a distinct counter even when a user has already left.
void path_usage(World& w, Object* point, Object* user, bool join) {
    auto& users = object_array(w, point, "Users");
    auto** list = static_cast<Object**>(users.data);
    int usage = integer(w, point, "UsageCount");
    if (join) {
        for (int i = 0; i < users.num; ++i)
            if (list[i] == user) return;
        const int idx = users.num;
        array_resize(users, idx + 1, sizeof(Object*));
        static_cast<Object**>(users.data)[idx] = user;
        note_reference(point, user);
        set_int(w, point, "UsageCount", usage + 1);
    } else if (usage > 0) {
        set_int(w, point, "UsageCount", usage - 1);
        int n = 0;
        for (int i = 0; i < users.num; ++i)
            if (list[i] != user) list[n++] = list[i];
        if (n != users.num) array_resize(users, n, sizeof(Object*));
    }
}

template<bool join>
void td_occupy(Vm& vm, Frame& f, Object* point, uint8_t*) {
    auto* user = vm.get_object(f);
    vm.finish(f);
    path_usage(*vm.world, point, user, join);
}

void td_usage(Vm& vm, Frame& f, Object* point, uint8_t* result) {
    vm.finish(f);
    if (result) put_int(result, integer(*vm.world, point, "UsageCount"));
}

void td_reach_spec(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    auto* to = vm.get_object(f);
    vm.finish(f);
    if (result) put_object(result, reach_spec(self, to));
}

using path::Field;
using path::SpecFields;

struct NodeFields : path::Nearby {
    explicit NodeFields(Object* o)
        : Nearby(o), cover(o && apt::is_a(o, "CoverSlotMarker")), move(o && apt::is_a(o, "TdMoveNode")) {}

    bool cover, move;
    Field previous{type, "previousPath"};
    Field next_ordered{type, "nextOrdered"};
    Field prev_ordered{type, "prevOrdered"};
    Field visited{type, "bAlreadyVisited"};
    Field endpoint{type, "bEndPoint"};
    Field transient_end{type, "bTransientEndPoint"};
    Field weight{type, "visitedWeight"};
    Field extra{type, "ExtraCost"};
    Field transient{type, "TransientCost"};
    Field fear{type, "FearCost"};
    Field cost{type, "Cost"};
    Field special{type, "SpecialMoveCost"};
    Field flying{type, "bFlyingPreferred"};
    Field holder{type, "AnchoredPawn"};
    const Property* links = apt::find_property(type, "PathList");
    bool direct = !search_slow && next.holds(PropKind::Object) && previous.holds(PropKind::Object) &&
                  next_ordered.holds(PropKind::Object) && prev_ordered.holds(PropKind::Object) &&
                  position.holds(PropKind::Struct) && blocked.holds(PropKind::Bool) &&
                  visited.holds(PropKind::Bool) && endpoint.holds(PropKind::Bool) &&
                  transient_end.holds(PropKind::Bool) && flying.holds(PropKind::Bool) &&
                  holder.holds(PropKind::Object) && weight.holds(PropKind::Int) &&
                  extra.holds(PropKind::Int) && transient.holds(PropKind::Int) && fear.holds(PropKind::Int) &&
                  cost.holds(PropKind::Int) && (!move || special.holds(PropKind::Int));

    apt::Value paths(Object* node) const {
        if (!type) return apt::property(node, "PathList");
        return {links, links && node->props ? node->props + links->offset : nullptr};
    }
};

// What all links out of one node have in common: the place he comes from and
// the bots that already use the node. Nothing changes it while the search
// looks at those links.
struct Leaving {
    Object *prev, *from;
    const NodeFields &prior_node, &source;
    bool keep;  // the reference search asks again for each link
    bool placed = false;
    int others = -1;
    Vec3 at{}, prior{};

    void place(World& w) {
        if (placed && keep) return;
        placed = true;
        at = source.position.location(w, from);
        if (prev) prior = direction(prior_node.position.location(w, prev), at);
    }
};

// 0x011e7c00: too short a run after too sharp a turn. `dot` compares the two directions.
bool short_run(float dot, float length) {
    return (length < 500.f && dot < -.5f) || (length < 450.f && dot < -.3f) || (length < 400.f && dot < -.1f) ||
           (length < 350.f && dot < .2f) || (length < 300.f && dot < .5f);
}

// What a link with a move costs more than a walk, TdMoveReachSpec 0x012433b0 and TdReachSpec_Vault 0x01244410.
int move_cost(World& w, Object* spec, Object* prev, Object* from, Object* to) {
    int total = 0;
    auto* before = prev && !apt::is_a(spec, "TdReachSpec_GrabHeave") ? w.get_object(prev, "previousPath") : nullptr;
    if (before) {
        const auto a = w.get_vec(before, "Location"), b = w.get_vec(prev, "Location"), c = w.get_vec(from, "Location");
        const auto dir = direction({a.x, a.y, 0}, {b.x, b.y, 0});
        const float x = c.x - b.x, y = c.y - b.y, length = detmath::sqrt(x*x + y*y), scale = 1.f / length;
        if (short_run(y*scale*dir.y + scale*x*dir.x, length)) total += integer(w, spec, "WalkToNodeCost");
    }
    if (apt::is_a(spec, "TdReachSpec_Vault") && apt::is_a(to, "TdMoveNode_Vault"))
        total += integer(w, to, w.get_bool(spec, "bHighVault") ? "iHighVaultCost" : "iVaultOntoCost");
    return total;
}

// The links of the engine between two covers have a cost of their own: ForcedReachSpec 0x00f9fdc0, SwatTurn 0x00f9fec0,
// CoverSlip 0x00f9fef0, Mantle 0x00f9fe60, FloorToCeiling 0x00f9ff70, WallTrans 0x00f9ff30. Most ask for a move the pawn
// must know. The limits, the turns and the other bots do not count there. A cover slip and a node with bSpecialForced ask
// the script of the node, SpecialCost (0x00f9f8b0), in place of its own cost: no script of the game answers more than 0.
int forced_cost(World& w, Object* spec, Object* pawn, Object* from, Object* to, int distance, int node) {
    const auto taken = [&](Object* at) {
        auto* by = at ? w.get_object(at, "AnchoredPawn") : nullptr;
        return by && by != pawn;
    };
    if (apt::is_a(spec, "CoverSlipReachSpec")) return w.get_bool(pawn, "bCanCoverSlip") ? distance : kBlocked;
    if (apt::is_a(spec, "MantleReachSpec"))
        return w.get_bool(pawn, "bCanMantle") && !taken(from) && !taken(to) ? distance + node : kBlocked;
    if (apt::is_a(spec, "FloorToCeilingReachSpec"))
        return w.get_bool(pawn, "bCanClimbCeilings") && !taken(to) ? node + 100 : kBlocked;
    if (apt::is_a(spec, "WallTransReachSpec")) return w.get_bool(pawn, "bCanClimbCeilings") ? distance : kBlocked;
    if (!apt::is_a(spec, "SwatTurnReachSpec") && w.get_bool(to, "bSpecialForced")) return distance;
    return distance + node;
}

// TdReachSpec::CostFor (0123CFF0) and GetDefaultCostFor (01242770). The radius, flags and current limits
// apply to the querying pawn. Extra and transient costs belong to the node.
struct Travel {
    World& w;
    Object *bot, *pawn, *anchor, *goal, *limits;
    Vec3 origin, size;
    double goal_height, off_goal;  // of the place he looks for. Floors are often 200 apart, the limit itself
    int fall_speed;
    int capabilities;
    bool safer;
    apt::Value old_path;
    std::optional<path::TravelInputs> inputs;
    Object* player_node = nullptr;  // for the safer paths alone
    Vec3 last_seen{};

    Travel(World& world, Object* who, Object* p, Object* start, Object* target, Vec3 finish)
        : w(world), bot(who), pawn(p), anchor(start), goal(target), limits(w.get_object(bot, "PathLimits")),
          origin(w.get_vec(pawn, "Location")), size(actor_shape(w, pawn).half_extent),
          goal_height(w.get_vec(bot, "PathfindingGoalPos").z), off_goal(std::fabs(double(origin.z) - goal_height)),
          fall_speed(path::fall_speed(w, pawn)),
          capabilities(path::capabilities(w, pawn)),
          safer(w.get_bool(bot, "bUseSaferPaths")), old_path(apt::property(bot, "OldPath")) {
        if (limits && (!w.get_bool(limits, "bEnabled") || me_inside_path_limits(w, limits, finish)))
            limits = nullptr;
        if (auto* manager = safer ? w.get_object(bot, "AIManager") : nullptr) {
            player_node = w.get_object(manager, "PlayerNavigationPoint");
            last_seen = w.get_vec(manager, "LastSeenLocation");
        }
    }

    // A safer path keeps away from the nodes that see the player: 0 closes the link.
    int exposure(Object* spec, Object* to, Vec3 end) const {
        const float away = distance(end, last_seen);
        const int factor = away < 400.f ? 0 : away < 1000.f ? 3 : away < w.get_float(spec, "ExposureDistanceLimit") ? 2 : 1;
        if (factor == 1) return 1;
        const auto seen = apt::property(to, "CanSeeMePoints");
        for (int i = 0, n = seen.array().num; i < n; ++i)
            if (seen.element(i).object() == player_node) return factor;
        return 1;
    }

    // Keep the edge loop and its most frequent tests together. The
    // populated-path penalty still reads the live list of users.
    template<bool direct = false>
#if defined(__GNUC__)
    __attribute__((always_inline))
#endif
    inline int cost(Object* spec, const SpecFields& edge, Leaving& leaving,
                    Object* to, const NodeFields& target) const {
        if (!spec || !to || !w.is_live(to) ||
            (edge.type ? edge.proscribed : apt::is_a(spec, "ProscribedReachSpec")) ||
            edge.radius.number<direct>(w, spec) < int(size.x) || edge.height.number<direct>(w, spec) < int(size.z) ||
            edge.landing.number<direct>(w, spec) > fall_speed ||
            target.blocked.flag<direct>(w, to))
            return kBlocked;
        const int flags = edge.flags.number<direct>(w, spec);
        if (flags & ~capabilities) return kBlocked;
        if (edge.type ? edge.forced : apt::is_a(spec, "ForcedReachSpec"))
            return std::clamp(forced_cost(w, spec, pawn, leaving.from, to, edge.distance.number<direct>(w, spec),
                                          target.cost.number<direct>(w, to)), 1, kBlocked);
        if (to != goal && (target.type ? target.cover : apt::is_a(to, "CoverSlotMarker"))) return kBlocked;
        const auto end = target.position.location<direct>(w, to);
        if (limits && !me_inside_path_limits(w, limits, end)) return kBlocked;
        if (inputs) {
            if (inputs->contains(spec)) return 1;
        } else if (!safer) {
            for (int i = 0, n = old_path.array().num; i < n; ++i)
                if (old_path.element(i).object() == spec) return 1;
        }
        int64_t total = int64_t(edge.distance.number<direct>(w, spec)) + target.cost.number<direct>(w, to);
        if (target.type ? target.move : apt::is_a(to, "TdMoveNode")) total += target.special.number<direct>(w, to);
        leaving.place(w);
        auto* from = leaving.from;
        const auto dir = direction(leaving.at, end);
        if (leaving.prev) {
            const auto prior = leaving.prior;
            const float dot = std::clamp(dir.x*prior.x + dir.y*prior.y, 0.f, 1.f);
            total += int(edge.turn.number<direct>(w, spec) * (1.f - dot*dot));
        }
        if (std::fabs(double(end.z) - goal_height) - off_goal > 200.) total += edge.height_diff.number<direct>(w, spec);
        if (flags & 8) total += edge.jump.number<direct>(w, spec);
        if (edge.type ? edge.move : apt::is_a(spec, "TdMoveReachSpec")) total += move_cost(w, spec, leaving.prev, from, to);
        const int64_t own = total;
        if (!safer && from == anchor && (inputs ? inputs->distance : w.get_float(bot, "EnemyDistance")) > 800.f) {
            if (w.get_float(pawn, "VelocityMagnitude2D") > w.get_float(pawn, "AnimationWalkSpeed") + 5.f) {
                float front[3];
                rot_to_vector(0, w.get_rot(pawn, "Rotation").yaw, front);
                if (dir.x*front[0] + dir.y*front[1] < .8f)
                    total += edge.direction_switch.number(w, spec);
            }
        }
        if (inputs ? inputs->avoid : !safer && w.get_bool(bot, "bAvoidPopulatedPaths") && w.get_object(bot, "Enemy")) {
            int others = leaving.others;
            if (others < 0 || !leaving.keep) {
                const auto peers = apt::property(from, "Users");
                const float threshold = inputs ? inputs->threshold : w.get_float(bot, "EnemyDistance") +
                    (w.get_float(bot, "EnemyDistance2d") < 800.f ? 50.f : 400.f);
                others = 0;
                for (int i = 0, n = peers.array().num; i < n; ++i) {
                    auto* peer = peers.element(i).object();
                    if (peer && peer != bot && w.get_float(peer, "EnemyDistance2d") <= threshold)
                        ++others;
                }
                leaving.others = others;
            }
            if (others) {
                float penalty = inputs ? inputs->populated : w.get_float(bot, "PopulatedPathsCost");
                if (!(penalty > 0.f)) penalty = w.get_float(spec, "UsageCost");
                total += int64_t((float(others - 1) * .05f + 1.f) * float(own) * penalty);
            }
        }
        if (player_node) {
            const int factor = exposure(spec, to, end);
            if (!factor) return kBlocked;
            total *= factor;
        }
        return int(std::clamp<int64_t>(total, 1, kBlocked));
    }
};

// APawn::ReachedPoint (00F31800) passes a null goal into +334.
// 012368F0 only adds DestinationOffset when a goal actor is present.
Object* standing_shape(World& w, Class* cls) { return w.get_object(cls ? cls->cdo : nullptr, "CylinderComponent"); }

// APawn::vf_294 (00F316F0). A pawn as the goal: near enough to hit it, and under or over it.
// ANavigationPoint::vf_294 (00EAE760). A node: one step higher or lower.
struct Margins { float up = 0.f, down = 0.f, side = 0.f; };
// `mine` is his size, `height` that of him standing.
Margins margins_of(World& w, Object* goal, const FieldView<body::Count>& him, Vec3 mine, float height) {
    const bool node = goal && is_node(goal);
    if (!node && (!goal || !is_pawn(goal))) return {};
    const auto its = actor_shape(w, goal).half_extent;
    if (node) {
        const float step = him.number(body::MaxStepHeight);
        return {std::max(0.f, its.z - height + step + 2.f), std::max(0.f, step + 2.f - its.z), 0.f};
    }
    float up = std::max(0.f, its.z - height);
    if (w.get_byte(goal, "Physics") == 2) up += 2.f * him.number(body::MaxJumpHeight);
    return {up, std::max(0.f, its.z - mine.z), its.x + std::min(him.number(body::MeleeRange), 1.5f * mine.x)};
}

// ATdBotPawn::vf_3A4 (012368F0).
bool reached(World& w, Object* pawn, Vec3 at, Vec3 point, Object* goal) {
    const auto him = body_of(w, pawn);
    const auto size = actor_shape(w, pawn).half_extent;
    const float height = std::max(size.z, w.get_float(standing_shape(w, pawn->cls), "CollisionHeight"));
    const auto margin = margins_of(w, goal, him, size, height);
    const float tolerance = size.x + margin.side + (goal ? him.number(body::DestinationOffset) : 0.f);
    const float x = point.x - at.x, y = point.y - at.y, xy = x*x + y*y;
    if (!(xy < 100.f * 100.f && me_place_taken(w, him.link(body::Controller), point)) && xy > tolerance * tolerance)
        return false;
    const float up = 2.f*height + margin.up - size.z, down = size.z + margin.down;
    float z = point.z - at.z;
    if (z > 0.f ? !(z > up) : !(-z > down)) return true;
    if (z > 0.f ? z > 2.f*up : -z > 2.f*down) return false;
    // On a slope the middle of a wide body is higher than the ground under it, and a node may be wider than he is.
    SweepHit under;
    if (z < 0.f && size.x > size.z) {
        if (!me_trace::movement_hit(w, pawn, at, {at.x, at.y, at.z - size.z}, {size.z, size.z, size.z}, 0x2086, under))
            return false;
        z = point.z - under.location.z;
    } else if (!me_trace::movement_hit(w, pawn, at, {at.x, at.y, at.z - 6.f}, size, 0x2086, under) ||
               !(under.normal.z < .95f) || under.normal.z < him.number(body::WalkableFloorZ)) {
        return false;
    }
    const float n = under.normal.z, rise = std::sqrt(1.f / (n*n) - 1.f);
    if (z < 0.f && height + rise * size.x > -z) return true;
    const float wide = goal ? actor_shape(w, goal).half_extent.x :
        w.get_float(standing_shape(w, w.linker().find_class("Engine.NavigationPoint")), "CollisionRadius");
    return wide > size.x && height + rise * (wide + 15.f - size.x) > z;
}

bool reached(World& w, Object* pawn, Vec3 point, Object* goal) {
    return reached(w, pawn, place_of(w, pawn), point, goal);
}

void td_reached_point(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    Vec3 point{};
    vm.get_struct(f, &point, sizeof point);
    auto* next = vm.get_object(f);
    vm.finish(f);
    const bool ok = reached(*vm.world, pawn, point, nullptr);
    if (ok && apt::is_a(next, "NavigationPoint")) me_set_bot_anchor(*vm.world, pawn, next);
    if (result) put_bool(result, ok);
}

void td_actor_reachable(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    auto* target = vm.get_object(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(bot, "Pawn");
    bool ok = false;
    if (pawn && target && w.is_live(pawn)) {
        const auto from = w.get_vec(pawn, "Location");
        const auto last = w.get_vec(bot, "FailedReachLocation");
        const float t = w.get_float(w.world_info(), "TimeSeconds");
        if (target != w.get_object(bot, "LastFailedReach") || t != w.get_float(bot, "FailedReachTime") ||
            from.x != last.x || from.y != last.y || from.z != last.z) {
            ok = me_is_helicopter(w, pawn) ? me_helicopter_can_reach(w, pawn, target)
                                           : me_bot_actor_reachable(w, pawn, target);
            if (!ok) {
                w.set_object(bot, "LastFailedReach", target);
                w.set_float(bot, "FailedReachTime", t);
                w.set_vec(bot, "FailedReachLocation", from);
            }
        }
    }
    if (result) put_bool(result, ok);
}

// The cosine of the angle at a between b and c.
float cosine(Vec3 a, Vec3 b, Vec3 c) {
    const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z}, v{c.x - a.x, c.y - a.y, c.z - a.z};
    const float lu = distance(a, b), lv = distance(a, c);
    return lu > 1.e-4f && lv > 1.e-4f ? (u.x*v.x + u.y*v.y + u.z*v.z) / (lu * lv) : 0.f;
}

// ATdAIController::ShouldOffsetCorners (011E9F40): on patrol, at the pace of a walk.
bool cuts_corners(World& w, Object* bot, Object* pawn) {
    const auto him = body_of(w, pawn);
    const auto mind = brain_of(w, bot);
    return !mind.flag(brain::bIsWalkingToNode) && !mind.flag(brain::bWaitForRotation) && him.flag(body::bIsWalking) &&
           him.number(body::AnimationWalkSpeed) + 5.f > him.number(body::VelocityMagnitude2D);
}

// ANavigationPoint::GetDestination (00EAE440) for a policeman.
Vec3 destination(World& w, Object* bot, Object* pawn, Object* goal) {
    return is_node(goal) && cuts_corners(w, bot, pawn) ? me_corner_destination(w, bot, pawn, goal)
                                                                            : place_of(w, goal);
}

// ATdBotPawn::ValidAnchor (01233200). A search starts at the node he stands
// on or the one a move holds for him, never at one he has left.
bool valid_anchor(World& w, Object* pawn, Vec3 at) {
    auto* node = w.get_object(pawn, "Anchor");
    if (!node || !w.is_live(node)) return false;
    if (!w.get_bool(pawn, "bForceKeepAnchor")) {
        const Vec3 size = actor_shape(w, pawn).half_extent;
        const bool crouch = w.get_bool(pawn, "bCanCrouch");
        const auto room = apt::property(node, "MaxPathSize");
        if (w.get_bool(node, "bBlocked") ||
            room.field("Radius").as<float>(PropKind::Float) < (crouch ? w.get_float(pawn, "CrouchRadius") : size.x) ||
            room.field("Height").as<float>(PropKind::Float) < (crouch ? w.get_float(pawn, "CrouchHeight") : size.z) ||
            !reached(w, pawn, at, destination(w, w.get_object(pawn, "Controller"), pawn, node), node)) return false;
    }
    w.set_float(pawn, "LastValidAnchorTime", w.get_float(w.world_info(), "TimeSeconds"));
    w.set_object(pawn, "LastAnchor", node);
    return true;
}
bool valid_anchor(World& w, Object* pawn) { return valid_anchor(w, pawn, w.get_vec(pawn, "Location")); }

// 011ECF30. The route starts at the anchor unless he can go straight to the
// node after it: moving that way, or standing on a link that leads there.
Object* first_node(World& w, Object* bot, Object* pawn, Object* start, const std::vector<Object*>& route, float away,
                   RouteRays& rays) {
    if (route.empty()) return start;
    auto* next = route.front();
    const bool needs_speed = w.get_bool(next, "bNeedsVelocityToTrigger");
    const Vec3 at = w.get_vec(pawn, "Location"), to = w.get_vec(next, "Location");
    if (w.get_byte(pawn, "CurrentWalkingState")) {
        if (needs_speed) return start;
        if (next == w.get_object(bot, "OldMoveTarget")) return next;
        if (w.get_float(pawn, "VelocityMagnitude2D") > w.get_float(pawn, "AnimationWalkSpeed") + 5.f ||
            std::abs(integer(w, pawn, "CurrentRotationSpeed")) >= integer(w, pawn, "MaxRotationSpeed")) {
            const auto v = w.get_vec(pawn, "Velocity");
            const float ahead = cosine(at, {at.x + v.x, at.y + v.y, at.z + v.z}, to);
            if (ahead <= .7f && ahead >= -.5f) return start;
        }
        return me_bot_clear_way(w, pawn, to, &rays) ? next : start;
    }
    if (!(away > 0.f)) return next;
    if (auto* on = me_node_on_link(w, pawn, route)) return on;
    return !needs_speed && me_bot_clear_way(w, pawn, to, &rays) ? next : start;
}

void drop_node(World& w, Object* bot, Object* pawn);

// The end of set_route, and 011ED220.
void trim_route(World& w, Object* bot, Object* pawn, RouteRays& rays) {
    auto& route = object_array(w, bot, "RouteCache");
    auto node = [&](int i) { return static_cast<Object**>(route.data)[i]; };
    const auto at = w.get_vec(pawn, "Location");
    // Past the node before a jump, with the speed for it: straight to the jump.
    if (route.num > 1 && w.get_bool(node(1), "bNeedsVelocityToTrigger") &&
        w.get_float(pawn, "VelocityMagnitude") > 400.f) {
        Vec3 jump = w.get_vec(node(1), "Location"), before = w.get_vec(node(0), "Location"), here = at;
        const Vec3 u = direction(jump, before);
        float front[3];
        const auto facing = w.get_rot(pawn, "Rotation");
        rot_to_vector(facing.pitch, facing.yaw, front);
        const Vec3 v = direction(jump, here);
        if (u.x*v.x + u.y*v.y > .95f && front[0]*u.x + front[1]*u.y < -.95f && me_bot_clear_way(w, pawn, jump, &rays))
            drop_node(w, bot, pawn);
    }
    // On his way to a node that the new route also passes: keep to it.
    auto *target = w.get_object(bot, "OldMoveTarget"), *anchor = w.get_object(bot, "OldAnchor");
    const auto old = apt::property(bot, "OldPath");
    auto* left = old.array().num ? old.element(0).object() : nullptr;
    if (!target || !anchor || !route.num || !left || !w.get_object(left, "Start") ||
        (target == node(0) && anchor == w.get_object(pawn, "Anchor")) ||
        (apt::is_a(target, "NavigationPoint") && w.get_bool(target, "bIsSpecialMove"))) return;
    int i = 0;
    while (i < route.num && node(i) != target) ++i;
    if (i == route.num || !me_bot_clear_way(w, pawn, w.get_vec(target, "Location"), &rays) ||
        !me_bot_clear_way(w, pawn, w.get_vec(anchor, "Location"), &rays)) return;
    auto** nodes = static_cast<Object**>(route.data);
    std::memmove(nodes, nodes + i, (route.num - i) * sizeof(Object*));
    array_resize(route, route.num - i, sizeof(Object*));
    me_set_bot_anchor(w, pawn, anchor);
}

// The first one is the answer of a search: vf_370 of ATdAIController, SetPath (0x011eaa40).
int route_length(World& w, Object* bot) {
    const auto mind = brain_of(w, bot);
    return (mind.at ? mind.at[brain::RouteCache].read<ScriptArray>(bot) : object_array(w, bot, "RouteCache")).num;
}

Object* route_node(World& w, Object* bot, int i) {
    const auto mind = brain_of(w, bot);
    const auto route = mind.at ? mind.at[brain::RouteCache].read<ScriptArray>(bot) : object_array(w, bot, "RouteCache");
    return i < route.num ? static_cast<Object**>(route.data)[i] : nullptr;
}

// ATdAIController::SetRouteCache (011EF6A0). The search left the way back from its last node: here is the way there.
void set_route(World& w, Object* bot, Object* pawn, Object* end, float start_away, float end_away, RouteRays& rays) {
    w.set_object(bot, "RouteGoal", end);
    w.set_float(bot, "RouteDist", float(integer(w, end, "visitedWeight")) + end_away);
    w.set_object(end, "nextOrdered", nullptr);
    std::vector<Object*> route;
    auto* start = end;
    while (auto* prev = w.get_object(start, "previousPath")) {
        w.set_object(prev, "nextOrdered", start);
        route.push_back(start);
        start = prev;
    }
    std::reverse(route.begin(), route.end());
    auto* first = first_node(w, bot, pawn, start, route, start_away, rays);
    if (first == start) route.insert(route.begin(), start);
    else route.erase(route.begin(), std::find(route.begin(), route.end(), first));
    auto& cache = object_array(w, bot, "RouteCache");
    array_resize(cache, int(route.size()), sizeof(Object*));
    std::memcpy(cache.data, route.data(), route.size() * sizeof(Object*));
    for (auto* node : route) note_reference(bot, node);
    trim_route(w, bot, pawn, rays);
    if (cache.num < 2) return;
    auto** nodes = static_cast<Object**>(cache.data);
    auto* spec = reach_spec(nodes[0], nodes[1]);
    w.set_float(pawn, "NextPathRadius", spec ? float(integer(w, spec, "CollisionRadius")) : 0.f);
}

// Equal accumulated weights retain the first link selected by the cooked
// PathList. Never use pointer values to break ties on host and ARM.
struct Pending {
    int weight, ordinal;
    Object* node;
    bool operator<(const Pending& rhs) const {
        return weight == rhs.weight ? ordinal > rhs.ordinal : weight > rhs.weight;
    }
};

// 00F35730. The node of a pawn that he looks for: the one it stands on or goes to, or the last one found for it.
Object* node_of_goal(World& w, Object* pawn, Object* goal) {
    auto* bot = w.get_object(goal, "Controller");
    Object* node = nullptr;
    if (valid_anchor(w, goal)) {
        node = w.get_object(goal, "Anchor");
    } else if (const auto* state = bot ? w.script_state(bot) : nullptr; state && state->latent && (!state->latent_id || state->latent_id == 503)) {
        auto* to = w.get_object(bot, "MoveTarget");
        if (to && w.is_live(to) && apt::is_a(to, "NavigationPoint")) node = to;
    }
    if (!node) {
        node = w.get_object(goal, "LastAnchor");
        const float now = w.get_float(w.world_info(), "TimeSeconds"), young = w.get_byte(goal, "Physics") == 2 ? 1.f : .25f;
        if (!node || !w.is_live(node) || node == w.get_object(pawn, "Anchor") || !bot ||
            !(now - w.get_float(goal, "LastValidAnchorTime") < young) || !me_controller_sees(w, bot, node)) return nullptr;
    }
    return me_usable_anchor(w, pawn, node) ? node : nullptr;
}

// ATdBotPawn 012359C0, called by AController 00FA3370. No route when no path leads to the end: the PC never reads
// bReturnPartial.
Object* find_path(World& w, Object* bot, Object* actor, Vec3 finish, int max_length) {
    perf::FrameTimer timer(&perf::FrameTimers::path);
    auto* pawn = w.get_object(bot, "Pawn");
    if (!pawn || !w.is_live(pawn)) return nullptr;
    w.set_bool(bot, "bPreparingMove", false);
    w.set_float(bot, "LastRouteFind", w.get_float(w.world_info(), "TimeSeconds"));
    w.set_float(pawn, "NextPathRadius", 0.f);
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    if (w.get_float(pawn, "FindAnchorFailedTime") == now) return nullptr;  // no second search in one tick
    const auto at = w.get_vec(pawn, "Location");
    // No script and no motion until the route is ready.
    RouteRays rays(at);
    float start_away = 0.f, end_away = 0.f;
    const bool to_pawn = apt::is_a(actor, "Pawn");
    auto* end = apt::is_a(actor, "NavigationPoint") ? actor : to_pawn ? node_of_goal(w, pawn, actor) : nullptr;
    const bool given = end && w.is_live(end);
    auto* start = w.get_object(pawn, "Anchor");
    const bool kept = valid_anchor(w, pawn);
    if (!kept) {
        start = me_nearby_node(w, pawn, at, true, &start_away, &rays);
        me_set_bot_anchor(w, pawn, start);
    }
    if (!start) {
        w.set_float(pawn, "FindAnchorFailedTime", now);
        return nullptr;
    }
    if (given) {
        const auto to = w.get_vec(end, "Location");  // 01235B22, in the 53 bits of the PC
        const double x = double(to.x) - finish.x, y = double(to.y) - finish.y, z = double(to.z) - finish.z;
        end_away = float(std::sqrt(z*z + y*y + x*x));
    } else {
        end = me_nearby_node(w, pawn, finish, false, &end_away, &rays, actor);
        if (!end) return nullptr;
        if (to_pawn) {  // 00F2E490: the next search of this pawn starts from it
            w.set_object(actor, "LastAnchor", end);
            w.set_float(actor, "LastValidAnchorTime", now);
        }
    }
    auto& cache = object_array(w, bot, "RouteCache");
    // Both ends at one node: he stays, or goes to the node first.
    if (end == start && !(kept && given)) {
        array_resize(cache, 0, sizeof(Object*));
        auto* only = start;
        if (!(w.get_float(pawn, "VelocityMagnitude") > 350.f)) {
            const auto origin = w.get_vec(start, "Location");
            if (me_bot_reached(w, pawn, at, origin, actor) || cosine(origin, finish, at) > .9f)
                only = apt::is_a(actor, "NavigationPoint") ? actor : nullptr;
        }
        if (!only) return nullptr;
        array_resize(cache, 1, sizeof(Object*));
        *static_cast<Object**>(cache.data) = only;
        note_reference(bot, only);
        return only;
    }
    const int mask = integer(w, bot, "PathNetworkMask");
    const int a = integer(w, start, "NetworkID"), b = integer(w, end, "NetworkID");
    const bool apart = (a & mask) != (b & mask) && a != -1 && b != -1;
    if (max_length <= 0 || max_length > kBlocked) max_length = kBlocked;
    array_resize(cache, 0, sizeof(Object*));
    auto search = [&](bool slow, auto remember) -> Object* {
        Travel travel(w, bot, pawn, start, actor, finish);
        const bool flies = w.get_bool(pawn, "bCanFly");
        if (w.get_bool(pawn, "bCanCrouch"))  // 00FB0BBF: low and thin places are open to him
            travel.size = {w.get_float(pawn, "CrouchRadius"), 0.f, w.get_float(pawn, "CrouchHeight")};
        if (!slow && !travel_slow && !travel.safer) travel.inputs.emplace(w, bot, travel.old_path);
        path::Rows<NodeFields> nodes(slow);
        path::Rows<SpecFields> specs(slow);
        bool have_start = false, have_end = false;
        const auto reset = [&](auto kind, Object* p, const NodeFields& row) {
            constexpr bool direct = decltype(kind)::value;
            row.previous.set_link<direct>(w, p, nullptr);
            row.next_ordered.set_link<direct>(w, p, nullptr);
            row.prev_ordered.set_link<direct>(w, p, nullptr);
            row.visited.set_flag<direct>(w, p, false);
            row.endpoint.set_flag<direct>(w, p, p == end || row.transient_end.flag<direct>(w, p));
            row.transient_end.set_flag<direct>(w, p, false);
            row.weight.store<direct>(w, p, kBlocked);
            const auto cost = int64_t(row.extra.number<direct>(w, p)) + row.transient.number<direct>(w, p) +
                              row.fear.number<direct>(w, p) + (flies && !row.flying.flag<direct>(w, p) ? 4000 : 0);
            row.cost.store<direct>(w, p, int(std::clamp<int64_t>(cost, -kBlocked, kBlocked)));
            row.transient.store<direct>(w, p, 0);
            // 00EBAA80: the dead leave their node.
            if (auto* holder = row.holder.link<direct>(w, p); holder && w.is_live(holder) &&
                (!w.get_object(holder, "Controller") || integer(w, holder, "Health") <= 0))
                row.holder.set_link<direct>(w, p, nullptr);
            return row.next.link<direct>(w, p);
        };
        for (auto* p = w.get_object(w.world_info(), "NavigationPointList"); p;) {
            const auto& row = nodes(p);
            remember(p);
            have_start |= p == start;
            have_end |= p == end;
            p = row.direct && p->props ? reset(std::true_type{}, p, row)
                                       : reset(std::false_type{}, p, row);
        }
        if (!have_start || !have_end || apart) return nullptr;
        std::priority_queue<Pending> open;
        int ordinal = 0;
        const auto& initial = nodes(start);
        const int behind = int(std::lrint(start_away));
        initial.weight.store(w, start, behind);
        open.push({behind, ordinal++, start});
        Object* best = nullptr;
        while (!open.empty()) {
            const auto next = open.top();
            open.pop();
            auto* from = next.node;
            const auto& source = nodes(from);
            if (source.visited.flag(w, from)) continue;
            remember(from);
            source.visited.set_flag(w, from, true);
            if (source.endpoint.flag(w, from)) {
                best = from;
                break;
            }
            auto* prev = source.previous.link(w, from);
            const auto& prior = prev ? nodes(prev) : source;
            Leaving leaving{prev, from, prior, source, !slow && !search_slow};
            const auto links = source.paths(from);
            for (int i = 0, n = links.array().num; i < n; ++i) {
                auto* spec = links.element(i).object();
                const auto& edge = specs(spec);
                auto* to = edge.target(spec);
                if (!to) continue;
                const auto& target = nodes(to);
                if (target.visited.flag(w, to)) continue;
                const int weight = next.weight +
                    (edge.direct && target.direct && spec->props && to->props
                         ? travel.cost<true>(spec, edge, leaving, to, target)
                         : travel.cost(spec, edge, leaving, to, target));
                if (weight > max_length || weight >= target.weight.number(w, to)) continue;
                remember(to);
                target.weight.store(w, to, weight);
                target.previous.set_link(w, to, from);
                open.push({weight, ordinal++, to});
            }
        }
        return best;
    };
    Object* best = nullptr;
#ifndef __vita__
    static const bool check = std::getenv("ME_CHECK_PATH") || std::getenv("ME_CHECK_TRAVEL");
    if (check && !me_path_slow) {
        struct Count {
            unsigned long long searches = 0;
            ~Count() { std::fprintf(stderr, "ME_CHECK_TRAVEL searches=%llu\n", searches); }
        };
        static thread_local Count count;
        ++count.searches;
        // Only scalar node fields change in the search. Save even endpoints
        // reached by a link outside the world's navigation list.
        struct Copy { std::vector<uint8_t> before, after; };
        std::unordered_map<Object*, Copy> copies;
        auto* expected = search(true, [&](Object* o) {
            if (o->props && copies.try_emplace(o).second)
                copies[o].before.assign(o->props, o->props + o->props_size);
        });
        for (auto& [o, copy] : copies) {
            copy.after.assign(o->props, o->props + o->props_size);
            std::memcpy(o->props, copy.before.data(), copy.before.size());
        }
        best = search(false, [&](Object* o) {
            if (o->props && !copies.count(o)) throw VmError{"unexpected path write"};
        });
        if (best != expected) throw VmError{"path result mismatch"};
        for (auto& [o, copy] : copies)
            if (std::memcmp(o->props, copy.after.data(), copy.after.size()))
                throw VmError{"path node mismatch: " + o->path()};
    } else
#endif
        best = search(me_path_slow, [](Object*) {});
    if (!best) return nullptr;
    set_route(w, bot, pawn, best, start_away, end_away, rays);
    return route_node(w, bot, 0);
}

template<bool toward>
void td_find_path(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    Object* target = nullptr;
    Vec3 goal{};
    if (toward) {
        target = vm.get_object(f);
        vm.get_bool(f);  // bWeightDetours is not used by TdAIController.
        if (target) goal = vm.world->get_vec(target, "Location");
    } else {
        vm.get_struct(f, &goal, sizeof goal);
    }
    int length = vm.get_int(f);
    if (!vm.last_parm_given()) length = 0;
    vm.get_bool(f);  // bReturnPartial, which 012359C0 never reads
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(bot, "Pawn");
    Object* move = nullptr;
    if (toward && target && me_is_helicopter(w, pawn)) move = me_helicopter_find_path(w, pawn, target);
    else if (!toward || target) move = find_path(w, bot, target, goal, length);
    if (result) put_object(result, move);
}

}  // namespace

// 011E9550.
void me_update_route_distance(World& w, Object* bot) {
    auto* pawn = w.get_object(bot, "Pawn");
    if (!pawn) return;
    auto* goal = w.get_object(bot, "MoveGoal");
    auto at = w.get_vec(pawn, "Location");
    const auto cache = apt::property(bot, "RouteCache");
    const int count = cache.array().num;
    bool special = false;
    float length = 0.f;
    for (int i = 0; i < count; ++i) {
        auto* node = cache.element(i).object();
        if (!node) continue;
        special |= w.get_bool(node, "bIsSpecialMove");
        const auto to = w.get_vec(node, "Location");
        length += distance_xy(at, to);
        at = to;
    }
    if (goal && !count) length += distance_xy(at, w.get_vec(goal, "Location"));
    if (!goal) {
        const auto point = w.get_vec(bot, "MovePoint");
        if (point.x || point.y || point.z) length += distance_xy(at, point);
    }
    w.set_float(bot, "fCurrentRouteDistance", length);
    w.set_bool(bot, "bCurrentRouteContainsMoves", special);
}

namespace {

void td_update_distance(Vm& vm, Frame& f, Object* bot, uint8_t*) {
    vm.finish(f);
    me_update_route_distance(*vm.world, bot);
}

// 011EF480. Releases the first node of the route, the last one too. The
// caller in SubAction_MoveToGoal consumes bSkipPathFind on its next pass.
void drop_node(World& w, Object* bot, Object* pawn) {
    auto& route = object_array(w, bot, "RouteCache");
    if (route.num < 1) return;
    auto** nodes = static_cast<Object**>(route.data);
    auto* head = nodes[0];
    me_set_bot_anchor(w, pawn, head);
    w.set_bool(bot, "bSkipPathFind", true);
    w.set_bool(pawn, "bForceKeepAnchor", true);
    if (head) path_usage(w, head, bot, false);
    if (head && w.get_bool(head, "bIsSpecialMove") && apt::is_a(head, "TdMoveNode") && w.get_bool(head, "bForceNewPath"))
        set_int(w, bot, "UpdatePathInFrames", 2);
    std::memmove(nodes, nodes + 1, (route.num - 1) * sizeof(Object*));
    array_resize(route, route.num - 1, sizeof(Object*));
    w.set_bool(pawn, "bRunPastNode", false);
    if (auto* previous = w.get_object(bot, "MoveTarget"))
        w.set_object(bot, "OldMoveTarget", previous);
    w.set_object(bot, "MoveTarget", route.num ? static_cast<Object**>(route.data)[0] : nullptr);
}

// 011EE920 with 0, then 011EF480: the last node before a goal stays.
void advance_route(World& w, Object* bot, Object* pawn) {
    if (route_length(w, bot) == 1 && w.get_object(bot, "MoveGoal")) return;
    if (w.get_byte(pawn, "MovementState") != 16) drop_node(w, bot, pawn);
}

// 00F2EE30 and 01232E50. The time that he gets for a move.
float move_timeout(World& w, Object* bot, Object* pawn, Vec3 way) {
    float timeout = .5f;
    if (const float wanted = w.get_float(pawn, "DesiredSpeed"); wanted != 0.f) {
        const char* part = w.get_bool(pawn, "bIsCrouched") ? "CrouchedPct" : w.get_bool(pawn, "bIsWalking") ? "WalkingPct" : nullptr;
        const float factor = part ? std::max(2.f, 1.f / w.get_float(pawn, part)) : 2.f;
        const auto physics = w.get_byte(pawn, "Physics");
        const float speed = w.get_float(pawn, physics == 4 ? "AirSpeed" : physics == 3 ? "WaterSpeed" : "GroundSpeed");
        timeout = exact_length(way) * factor / (wanted * speed * .6f) + .5f;
    }
    if (w.get_bool(bot, "bPreparingMove") && w.get_object(bot, "PendingMover")) timeout += 2.f;
    return w.get_bool(pawn, "bIsSlowWalking") ? 2.f * timeout : timeout;
}

void stride_along(World& w, Object* bot, Object* pawn, Vec3 forward, int turn, float dt) {
    const auto him = body_of(w, pawn);
    const auto mind = brain_of(w, bot);
    const MeBotStride stride{
        him.number(body::AnimationWalkSpeed), him.number(body::AnimationRunSpeed),
        him.number(body::StandToWalk), him.number(body::WalkToRun), him.number(body::RunToWalk),
        him.flag(body::bIsWalking), him.flag(body::bIsSlowWalking), mind.flag(brain::bUseMomentum)
    };
    him.set(body::Acceleration, stride.acceleration(forward, him.place(body::Velocity), turn, dt));
}

bool can_do_move(World& w, Object* pawn, uint8_t move) {
    bool can = false;
    w.event_parms(pawn, "CanDoMove", [&](Function* fn, uint8_t* args) {
        args[fn->find_prop(names().make("NewMove"))->offset] = move;
    }, [&](Function* fn, const uint8_t* args) {
        can = bool_get(fn->return_prop, args + fn->return_prop->offset);
    });
    return can;
}

void set_move(World& w, Object* pawn, uint8_t move) {
    w.event_parms(pawn, "SetMove", [&](Function* fn, uint8_t* args) {
        args[fn->find_prop(names().make("NewMove"))->offset] = move;
    });
}

void set_walking(World& w, Object* pawn, bool walk) {
    w.event_parms(pawn, "SetWalking", [&](Function* fn, uint8_t* args) {
        for (auto* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Bool)
                bool_set(p, args + p->offset, walk);
    });
}

void aim_move(World& w, Object* pawn, int move, const char* event, Vec3 point) {
    const auto moves = apt::property(pawn, "Moves");
    if (moves.array().num <= move) return;
    w.event_parms(moves.element(move).object(), event, [&](Function* fn, uint8_t* args) {
        for (auto* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Struct)
                std::memcpy(args + p->offset, &point, sizeof point);
    });
}

// 01237600. A policeman does not go from rest to his speed: an animation
// that carries him starts the walk (42) or the run (43), and turns him on the
// spot first (45) when there is no room for it.
bool start_moving(World& w, Object* bot, Object* pawn, Vec3 delta, float away) {
    auto him = body_of(w, pawn);
    if (him.byte(body::MovementState) != 1 || away <= 10.f) return false;
    const bool idle = !him.byte(body::CurrentWalkingState);
    if (him.flag(body::bIsWalking)) {
        // His crouch is a state of his animation (0x01232F80), on its way too. The flag bIsCrouched is the player's.
        if (me_bot_crouches(w, pawn) || !idle || !can_do_move(w, pawn, 42)) return false;
        set_move(w, pawn, 42);
        return true;
    }
    const auto velocity = him.place(body::Velocity);
    const float speed = distance_xy({}, velocity);
    const bool standing = idle || speed < 1.e-8f;
    const auto& math = UeMath::get();
    const int yaw = him.turn(body::Rotation).yaw;
    const Vec3 dir = direction({}, delta);
    const bool facing = dir.x * math.cos_u(yaw) + dir.y * math.sin_u(yaw) > .95f;
    if (!standing && (speed > him.number(body::AnimationWalkSpeed) + 5.f || facing ||
                      std::abs(him.whole(body::CurrentRotationSpeed)) >= him.whole(body::MaxRotationSpeed)))
        return false;
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    const auto at = him.place(body::Location);
    const bool runs = can_do_move(w, pawn, 43);
    if (runs) set_move(w, pawn, 43);
    him.renew();
    if (runs) {
        him.set(body::StartedRunningTimeStamp, now);
        return true;
    }
    if (!facing && standing) {
        aim_move(w, pawn, 45, "SetFocusPoint", {at.x + dir.x, at.y + dir.y, at.z + dir.z});
        him.renew();
        if (him.byte(body::MovementState) == 1 && can_do_move(w, pawn, 45)) {
            set_move(w, pawn, 45);
            return true;
        }
    } else if (!facing && now - him.number(body::StartedRunningTimeStamp) > .5f) {
        if (can_do_move(w, pawn, 41)) {
            set_move(w, pawn, 41);
            return true;
        }
        him.renew();
        const auto acceleration = him.place(body::Acceleration);
        him.set(body::Velocity, Vec3{});
        him.set(body::Acceleration, Vec3{});
        aim_move(w, pawn, 45, "SetFocusPoint", {at.x + dir.x * 300.f, at.y + dir.y * 300.f, at.z});
        him.renew();
        if (him.byte(body::MovementState) == 1 && can_do_move(w, pawn, 45)) {
            set_move(w, pawn, 45);
            return true;
        }
        him.renew();
        him.set(body::Velocity, velocity);
        him.set(body::Acceleration, acceleration);
    }
    him.renew();
    him.set(body::StartedRunningTimeStamp, now);
    return false;
}

// 01237BA0. The run into the last point of an order ends with a stop (41)
// that begins one stopping distance ahead of it.
bool stop_moving(World& w, Object* bot, Object* pawn, Vec3 delta, float away) {
    const auto him = body_of(w, pawn);
    const auto mind = brain_of(w, bot);
    if (him.byte(body::MovementState) != 1 || away <= 10.f || mind.flag(brain::IsMovingToCover) ||
        !mind.flag(brain::HaltAfterMoveToGoal) ||
        distance_xy({}, him.place(body::Velocity)) <= him.number(body::AnimationWalkSpeed) - 15.f) return false;
    const auto at = him.place(body::Location);
    const Vec3 point{at.x + delta.x, at.y + delta.y, at.z + delta.z};
    auto* goal = mind.link(brain::MoveGoal);
    const float off = distance_xy(point, mind.place(brain::MovePoint));
    if ((!goal || mind.link(brain::MoveTarget) != goal) && off * off >= 10.f) return false;
    bool ready = false;
    w.event_parms(bot, "PreStopMove", {}, [&](Function* fn, const uint8_t* args) {
        ready = bool_get(fn->return_prop, args + fn->return_prop->offset);
    });
    if (!ready) return false;
    aim_move(w, pawn, 41, "SetMoveDestination", point);
    if (!can_do_move(w, pawn, 41)) return false;
    set_move(w, pawn, 41);
    return true;
}

// 01234440. A policeman who runs away from where he must go turns round in his run (44), carried by a clip.
bool turn_running(World& w, Object* bot, Object* pawn, Vec3 point, float away) {
    auto him = body_of(w, pawn);
    auto mind = brain_of(w, bot);
    if (him.byte(body::CurrentWalkingState) != 4 || him.flag(body::bIsWalking) ||
        (him.flag(body::bRunPastNode) && away < 100.f)) return false;
    auto* goal = mind.link(brain::MoveGoal);
    const Vec3 end = goal ? place_of(w, goal) : mind.place(brain::MovePoint), at = him.place(body::Location);
    if (him.byte(body::MovementState) != 1 || !can_do_move(w, pawn, 44)) return false;
    him.renew();
    mind.renew();
    // Only the end of the order has to be more than 100 away.
    if (point.x == end.x && point.y == end.y && point.z == end.z) {
        const double x = end.x - at.x, y = end.y - at.y;
        if (!(std::sqrt(x * x + y * y) > 100.)) return false;
    }
    const float turn = std::abs(float(MeBotTurn::wrap(pc_yaw_of(point.x - at.x, point.y - at.y) - him.turn(body::Rotation).yaw)) * (360.f / 65536.f));
    if (!(turn > (mind.flag(brain::bFirstMoveTowards) ? 90.f : 125.f))) return false;
    set_move(w, pawn, 44);
    him.renew();
    him.set(body::bRunPastNode, false);
    return true;
}

// 01238BDC. A start animation (42, 43) owns his heading. So does a point that he looks at (TdFocusHandler.HasFocus,
// 01239820), and then he goes sideways or backwards.
bool keeps_heading(World& w, Object* bot, Object* pawn) {
    const auto him = body_of(w, pawn);
    const auto mind = brain_of(w, bot);
    const auto state = him.byte(body::MovementState);
    if (state == 42 || state == 43) return true;
    auto* focus = gaze_walk_off ? nullptr : mind.link(brain::PawnFocus);
    return focus && sp01::has_focus(w, focus);
}

// 01238B64..01238D42. `way` is the flat way to the place of his order, `aim` the way to the place he steers to.
void steer(World& w, Object* bot, Object* pawn, Vec3 way, Vec3 aim, float dt) {
    const auto him = body_of(w, pawn);
    const auto state = him.byte(body::MovementState);
    auto rotation = him.turn(body::Rotation);
    int delta = him.whole(body::DeltaRotation);
    const bool keeps = keeps_heading(w, bot, pawn);
    if (keeps) {
        him.put(body::CurrentRotationSpeed, 0);
    } else {
        MeBotTurn turn{
            him.whole(body::MaxRotationSpeed), him.whole(body::DiffForMaxRotationSpeed),
            him.whole(body::MinRotationAcceleration), him.whole(body::MaxRotationAcceleration),
            him.whole(body::RotationSpeedDiffForMaxAcceleration), him.whole(body::TurnFrictionTweak),
            him.whole(body::CurrentRotationSpeed), delta, him.number(body::SavedRotationTime)
        };
        auto before = him.place(body::DirectionOfMovement);
        rotation.yaw = turn.advance(MeBotTurn::yaw_of(before), MeBotTurn::yaw_of(aim), dt);
        rotation.pitch = rotation.roll = 0;
        delta = turn.delta;
        him.set(body::SavedRotationTime, turn.remaining);
        him.put(body::CurrentRotationSpeed, turn.speed);
        him.put(body::DeltaRotation, delta);
        him.set(body::Rotation, rotation);
        him.set(body::DesiredRotation, rotation);
        if (state == 1) him.put(body::LegRotation, rotation.yaw);
    }
    float ahead[3];
    rot_to_vector(rotation.pitch, rotation.yaw, ahead);
    const Vec3 forward{ahead[0], ahead[1], ahead[2]};
    him.set(body::DirectionOfMovement, forward);
    stride_along(w, bot, pawn, keeps && !gaze_walk_off ? way : forward, delta, dt);
}

// 011E7FD0. The first leg starts at the saved position.
Vec3 leg_start(World& w, Object* bot, Object* pawn) {
    const auto him = body_of(w, pawn);
    const auto mind = brain_of(w, bot);
    auto* anchor = him.link(body::Anchor);
    return !anchor || mind.flag(brain::bFirstDestination) ? mind.place(brain::StartingLocation)
                                                           : place_of(w, anchor);
}

int leg_radius(World& w, Object* bot) {
    const auto mind = brain_of(w, bot);
    auto* path = mind.link(brain::CurrentPath);
    return path ? link_of(w, path).whole(link::CollisionRadius) : 0;
}

// 012349E0. The place he steers to, ahead of him on the current leg, whatever he walks to.
Vec3 path_aim(World& w, Object* bot, Object* pawn, Vec3 at, Vec3 point, float away) {
    const auto him = body_of(w, pawn);
    const auto mind = brain_of(w, bot);
    if (!him.link(body::Anchor) && !mind.flag(brain::bFirstMoveTowards)) return point;
    Vec3 from = leg_start(w, bot, pawn);
    if (from.x == point.x && from.y == point.y && from.z == point.z) from = at;
    auto* head = route_node(w, bot, 0);
    const bool through = him.flag(body::bRunPastNode) ||
        (head && !node_of(w, head).flag(node::bIsSkippable) && node_of(w, head).flag(node::bNeedsVelocityToTrigger));
    return me_bot_path_aim(at, from, point, leg_radius(w, bot), him.whole(body::MaxLookAhead),
                           him.number(body::VelocityMagnitude2D), him.number(body::AnimationRunSpeed), through, away);
}

// 011EE920. The last point of an order is never skipped.
bool can_skip_node(World& w, Object* bot, Object* pawn, bool marked) {
    const auto him = body_of(w, pawn);
    const auto mind = brain_of(w, bot);
    if (him.byte(body::MovementState) == 16) return false;
    const int count = route_length(w, bot);
    if (marked) {
        auto *head = route_node(w, bot, 0), *next = route_node(w, bot, 1);
        auto* path = next ? reach_spec(head, next) : nullptr;
        if (path && apt::is_a(path, "TdReachSpec") && !w.get_bool(path, "bIsSkippable")) return false;
        if (!head || !node_of(w, head).flag(node::bIsSkippable) || (next && !node_of(w, next).flag(node::bIsSkippable))) return false;
    }
    return count + !mind.link(brain::MoveGoal) > 1;
}

// 012347C0 and 01234D10. A running policeman turns to the next node of his
// route before he reaches this one, as early as his look-ahead allows.
bool pass_node(World& w, Object* bot, Object* pawn, Vec3 at, Vec3 point, float away) {
    const auto him = body_of(w, pawn);
    const auto mind = brain_of(w, bot);
    const auto velocity = him.place(body::Velocity);
    const float speed = him.number(body::VelocityMagnitude2D), run = him.number(body::AnimationRunSpeed);
    const int look = him.whole(body::MaxLookAhead), count = route_length(w, bot);
    if (!(run > 0.f)) return false;
    auto *head = route_node(w, bot, 0), *next = route_node(w, bot, 1);
    const bool first = mind.flag(brain::bFirstMoveTowards);
    Vec3 from = leg_start(w, bot, pawn);
    if (first && can_skip_node(w, bot, pawn, true) && away < std::max(0.f, look / run * speed)) {
        const Vec3 leg{point.x - from.x, point.y - from.y, point.z - from.z};
        auto* target = mind.link(brain::MoveTarget);
        if (him.byte(body::CurrentWalkingState) == 4 && away < 100.f &&
            target != mind.link(brain::OldMoveTarget) && (!next || target != next)) {
            const Vec3 a = direction(point, next ? place_of(w, next) : mind.place(brain::MovePoint));
            const Vec3 b = direction({}, leg);
            if (a.x * b.x + a.y * b.y + a.z * b.z < .9f) {
                him.set(body::bRunPastNode, true);
                return false;
            }
        }
        if (velocity.x * leg.x + velocity.y * leg.y + velocity.z * leg.z > 0.f) {
            advance_route(w, bot, pawn);
            return true;
        }
    }
    if (!first && !him.link(body::Anchor)) return false;
    const bool stop_ahead = next && !node_of(w, next).flag(node::bIsSkippable);
    if (stop_ahead && away > 400.f) return false;
    if (from.x == point.x && from.y == point.y && from.z == point.z) from = at;
    const Vec3 u = direction({from.x, from.y, 0}, {point.x, point.y, 0});
    const float left = distance_xy(from, point) - ((at.x - from.x) * u.x + (at.y - from.y) * u.y);
    if (!(left < me_bot_look_ahead(leg_radius(w, bot), look, speed, run)) || mind.flag(brain::bIsWalkingToNode) ||
        !(velocity.x * u.x + velocity.y * u.y > 0.f)) return false;
    auto* path = mind.link(brain::CurrentPath);
    if ((path && (link_of(w, path).whole(link::reachFlags) & 8) && at.z - point.z >= 150.f) ||
        !can_skip_node(w, bot, pawn, false) || him.flag(body::bRunPastNode) ||
        (!stop_ahead && head && !node_of(w, head).flag(node::bIsSkippable))) return false;
    if (count == 1 && !mind.link(brain::MoveGoal)) mind.set(brain::bSkipReachableTest, true);
    advance_route(w, bot, pawn);
    return true;
}

Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot(Vec3 a, Vec3 b) { return (a.z*b.z + a.y*b.y) + a.x*b.x; }

// 011ED320. He must walk to node i of his route, because the next one is a jump or a vault that wants a straight run.
bool forced_to_walk(World& w, Object* bot, int i) {
    auto *node = route_node(w, bot, i), *next = route_node(w, bot, i + 1);
    if (!node) return false;
    const auto mind = brain_of(w, bot);
    auto *pawn = mind.link(brain::Pawn), *man = mind.link(brain::myPawn);
    const auto place = [&](Object* o) { return place_of(w, o); };
    const Vec3 leg = i ? minus(place(node), place(route_node(w, bot, i - 1))) : minus(mind.place(brain::Destination), place(pawn));
    const float length = exact_length(leg);
    if (!(length < 500.f)) return false;
    if (is_heave_node(node)) return true;
    if (!next || !node_of(w, next).flag(node::bNeedsVelocityToTrigger)) return false;
    if (apt::is_a(next, "TdMoveNode") && w.get_bool(next, "bForceWalkToStartNode")) return true;
    const auto walking = body_of(w, man).byte(body::CurrentWalkingState);
    // The PC reads a third node even when the route has two.
    if (auto* third = route_node(w, bot, 2); !i && walking == 4 && third) {
        const Vec3 heading = body_of(w, man).place(body::DirectionOfMovement);
        if (dot(heading, me_safe_normal(minus(place(next), place(pawn)), true)) > .94f &&
            dot(heading, me_safe_normal(minus(place(third), place(next)), true)) > .94f) return false;
    }
    const Vec3 after = minus(place(next), place(node));
    const float after_length = exact_length(after), a = 1.f / length, b = 1.f / after_length;
    const float cosine = dot({b*after.x, b*after.y, b*after.z}, {a*leg.x, a*leg.y, a*leg.z});
    if (!i && ((length < 300.f && walking != 4 && cosine < .7f) || (length < 400.f && !walking && cosine < .2f))) return true;
    return short_run(cosine, after_length);
}

// 011EE270.
void set_walking_to_node(World& w, Object* bot, bool on) {
    auto* body = w.get_object(bot, "myPawn");
    if (on) {
        if (w.get_float(body, "AnimationWalkSpeed") + 50.f > w.get_float(body, "VelocityMagnitude")) set_walking(w, body, true);
        w.set_bool(bot, "bIsWalkingToNode", true);
        w.set_float(bot, "MoveTimer", w.get_float(bot, "MoveTimer") + 5.f);
        return;
    }
    set_walking(w, body, false);
    w.set_bool(bot, "bIsWalkingToNode", false);
    if (auto* head = route_node(w, bot, 0); head && apt::is_a(head, "TdMoveNode_GrabHeave")) w.set_bool(bot, "bWaitForRotation", true);
    for (const char* field : {"Acceleration", "Velocity"}) w.set_vec(w.get_object(bot, "Pawn"), field, {});
    set_int(w, body, "CurrentRotationSpeed", 0);
}

// 01234200. Before a jump or a vault that he would reach at a bad angle, he walks to the node and stops there.
void line_up(World& w, Object* bot, Object* pawn, Vec3 delta, float away) {
    auto him = body_of(w, pawn);
    auto mind = brain_of(w, bot);
    if (!mind.flag(brain::bIsWalkingToNode) && !mind.flag(brain::bWaitForRotation)) {
        if (him.byte(body::MovementState) == 1 && forced_to_walk(w, bot, 0)) set_walking_to_node(w, bot, true);
        return;
    }
    auto *head = route_node(w, bot, 0), *next = route_node(w, bot, 1);
    if (!route_length(w, bot)) {
        set_walking_to_node(w, bot, false);
        mind.renew();
        mind.set(brain::bWaitForRotation, false);
        return;
    }
    if (!him.flag(body::bIsWalking) &&
        (him.number(body::AnimationWalkSpeed) + 50.f > him.number(body::VelocityMagnitude) || away < 250.f)) set_walking(w, pawn, true);
    him.renew();
    if (him.byte(body::CurrentWalkingState) != 2) return;
    const float left = delta.x*delta.x + delta.y*delta.y;
    if (!(left < 100.f)) {
        // Or he is near and already on the line of the next leg. The PC does not expect a route of one node here.
        if (!head || !next || node_of(w, head).flag(node::bIsSpecialMove) || !(left < 2500.f)) return;
        const Vec3 to = place_of(w, next), from_him = minus(to, him.place(body::Location)), leg = minus(to, place_of(w, head));
        const float his = exact_length({from_him.x, from_him.y, 0}), its = exact_length({leg.x, leg.y, 0}), a = 1.f / his, b = 1.f / its;
        if (!(his > its) || !((b*leg.y)*(a*from_him.y) + (b*leg.x)*(a*from_him.x) > .9999f)) return;
    }
    set_walking_to_node(w, bot, false);
}

// 0123B270. He has passed the node of a special move and goes on toward the next one.
bool passed_move_node(World& w, Object* pawn, Object* node, Vec3 next) {
    const Vec3 at = w.get_vec(node, "Location"), him = w.get_vec(pawn, "Location");
    const Vec3 way = me_safe_normal({next.x - at.x, next.y - at.y, 0}), from = me_safe_normal({him.x - at.x, him.y - at.y, 0});
    const auto rotation = w.get_rot(pawn, "Rotation");
    float f[3];
    rot_to_vector(rotation.pitch, rotation.yaw, f);
    const Vec3 v = w.get_vec(pawn, "Velocity");
    return (f[0]*way.x + f[1]*way.y) + f[2]*way.z > .5f && (f[0]*from.x + f[1]*from.y) + f[2]*from.z >= 0.f &&
           (v.y*from.y + v.z*from.z) + v.x*from.x >= 0.f;
}

// 00F2E980.
bool facing_wanted(World& w, Object* pawn) {
    const auto him = body_of(w, pawn);
    const int off = std::abs((him.turn(body::DesiredRotation).yaw & 0xffff) - (him.turn(body::Rotation).yaw & 0xffff));
    const int allowed = him.whole(body::AllowedYawError);
    return off < allowed || off > 0xffff - allowed;
}

// 011EFCA0. He has landed: the nodes behind him or within two metres are done, as long as the way to them is clear.
void drop_landed_nodes(World& w, Object* bot, Object* pawn) {
    const Vec3 at = w.get_vec(pawn, "Location");
    const auto rotation = w.get_rot(pawn, "Rotation");
    float f[3];
    rot_to_vector(rotation.pitch, rotation.yaw, f);
    while (can_skip_node(w, bot, pawn, true)) {
        const Vec3 node = w.get_vec(route_node(w, bot, 0), "Location"), to = minus(node, at);
        const bool behind = (f[2]*to.z + f[1]*to.y) + f[0]*to.x < 0.f;
        if (!behind && !((to.z*to.z + to.y*to.y) + to.x*to.x < 40000.f)) return;
        if (!me_bot_clear_way(w, pawn, node, nullptr)) return;
        drop_node(w, bot, pawn);
    }
}

// 01234660. He stands under or over a place and cannot get to it on foot. Its other half, a goal high above him, is never
// true for a man who walks: 01233F10 has made the way flat before.
bool out_of_reach(World& w, Object* pawn, Vec3 delta, const Object* goal) {
    return !goal && actor_shape(w, pawn).half_extent.x > exact_length({delta.x, delta.y, 0});
}

// 01237090. A runner whom she has not looked at for a second, and whose next node is behind her camera, stands on it at
// once and runs on to the one after it. Nobody else may use these two nodes, and that second one is a move.
bool runs_unseen(World& w, Object* bot, Object* pawn) {
    if (!(w.get_float(bot, "TimeSincePlayerLookedAtMe") > 1.f) || route_length(w, bot) <= 2) return false;
    auto *node = route_node(w, bot, 0), *next = route_node(w, bot, 1), *anchor = w.get_object(pawn, "Anchor");
    if (!w.get_bool(next, "bIsSpecialMove") || !anchor || w.get_bool(anchor, "bIsSpecialMove") ||
        integer(w, node, "UsageCount") != 1 || integer(w, next, "UsageCount") != 1) return false;
    const auto view = me_player_view(w, w.get_object(bot, "PlayerController"));
    auto spot = w.get_vec(node, "Location");
    float look[3];
    rot_to_vector(view.rotation.pitch, view.rotation.yaw, look);
    const Vec3 to = me_safe_normal(minus(spot, view.location), true);
    if (!((look[2]*to.z + look[1]*to.y) + look[0]*to.x < 0.f)) return false;
    const Vec3 way = me_safe_normal(minus(w.get_vec(next, "Location"), spot), true);
    // The PC asks for a test placement, which moves him without a touch and without a new base.
    if (!actor_test_spot(w, pawn, spot)) return false;
    w.set_vec(pawn, "Location", spot);
    me_bot_set_rotation(w, pawn, {0, pc_yaw_of(way.x, way.y), 0});
    set_move(w, pawn, 1);
    const Vec3 push = w.get_vec(pawn, "Acceleration");
    const double force = std::sqrt(double(push.x) * push.x + double(push.y) * push.y);
    w.set_vec(pawn, "Acceleration", {float(way.x * force), float(way.y * force), float(way.z * force)});
    const float speed = w.get_float(pawn, forced_to_walk(w, bot, 1) ? "AnimationWalkSpeed" : "AnimationRunSpeed");
    w.set_vec(pawn, "Velocity", {way.x * speed, way.y * speed, way.z * speed});
    drop_node(w, bot, pawn);
    if (w.get_bool(bot, "bIsWalkingToNode") || w.get_bool(bot, "bWaitForRotation")) set_walking_to_node(w, bot, false);
    w.set_bool(bot, "bWaitForRotation", false);
    w.set_bool(bot, "bMoveJustFinished", false);
    return true;
}

void td_forced_walk(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    const int offset = vm.get_int(f);
    vm.finish(f);
    if (result) put_bool(result, forced_to_walk(*vm.world, bot, offset));
}

// Ordinary walking path through ATdBotPawn::moveToward (01238760).
bool walk_toward(World& w, Object* bot, Object* pawn, Vec3 point, Object* goal) {
    auto him = body_of(w, pawn);
    auto mind = brain_of(w, bot);
    const auto renew = [&] { him.renew(), mind.renew(); };
    const float dt = him.number(body::ThisTick);
    if (dt < 1.e-6f || me_bot_busy_crouching(w, pawn)) return false;
    if (move_test_slow ? me_bot_crouches(w, pawn) : me_bot_crouch_state(w, pawn)) {
        w.event(bot, "Crouch"); // the flag of the event is false: he stands up first
        return false;
    }
    if (him.flag(body::bCanDoTakedownMoves) && runs_unseen(w, bot, pawn)) return false;
    if (!him.link(body::Controller) || him.flag(body::bAIIgnoreMoveInput)) return false;
    if (mind.flag(brain::bForceMoveTowardToReturn)) {
        mind.set(brain::bForceMoveTowardToReturn, false);
        return true;
    }
    if (mind.flag(brain::bMoveJustFinished)) {
        mind.set(brain::bMoveJustFinished, false);
        if (route_length(w, bot)) drop_node(w, bot, pawn);
        else if (auto* reached = mind.link(brain::MoveTarget))
            me_set_bot_anchor(w, pawn, apt::is_a(reached, "NavigationPoint") ? reached : nullptr);
        return true;
    }
    if (mind.flag(brain::bLandingDone)) {
        mind.set(brain::bLandingDone, false);
        const int count = route_length(w, bot);
        drop_landed_nodes(w, bot, pawn);
        if (route_length(w, bot) != count) return true;
    }
    if (mind.flag(brain::bWaitForRotation)) {
        if (!facing_wanted(w, pawn)) {
            mind.set(brain::MoveTimer, mind.number(brain::MoveTimer) + dt);
            return false;
        }
        mind.set(brain::bWaitForRotation, false);
        drop_node(w, bot, pawn);
        return true;
    }
    if (him.flag(body::bHasStoppedAtFinalGoal)) {
        him.set(body::bHasStoppedAtFinalGoal, false);
        mind.set(brain::bStopMoveToGoal, true);
        return true;
    }
    if (mind.flag(brain::bClearFirstMoveTowards)) {
        mind.set(brain::bFirstMoveTowards, false);
        mind.set(brain::bClearFirstMoveTowards, false);
    } else if (mind.flag(brain::bFirstMoveTowards)) {
        mind.set(brain::bClearFirstMoveTowards, true);
    }
    if (him.byte(body::Physics) != 1) return false;
    const auto at = him.place(body::Location);
    const Vec3 delta{point.x - at.x, point.y - at.y, 0.f}; // 01233F10 makes the way of a walk flat
    const float away = distance(at, point);
    if (away < .0001f) return true;
    const bool adjusting = mind.flag(brain::bAdjusting);
    const auto aim = path_aim(w, bot, pawn, at, point, away);
    him.set(body::aimPos, aim);
    line_up(w, bot, pawn, delta, away);
    renew();
    if (mind.flag(brain::bWaitForRotation)) return false;
    if (start_moving(w, bot, pawn, delta, away)) return false;
    if (stop_moving(w, bot, pawn, delta, away)) return true;
    renew();
    const auto state = him.byte(body::MovementState);
    const bool lining_up = mind.flag(brain::bIsWalkingToNode); // 011E7E40
    if (auto* next = route_node(w, bot, 1); !lining_up && next && goal && is_move_node(goal) &&
        node_of(w, goal).flag(node::bIsSpecialMove) && passed_move_node(w, pawn, goal, place_of(w, next))) {
        drop_node(w, bot, pawn);
        return true;
    }
    if (!lining_up && !him.flag(body::bRunPastNode) && state == 1 &&
        (goal ? me_bot_reached_destination(w, pawn, goal, &point) : reached(w, pawn, point, nullptr))) {
        him.set(body::Acceleration, Vec3{});
        advance_route(w, bot, pawn);  // 01232730, also while he steps aside
        return true;
    }
    if (!lining_up && turn_running(w, bot, pawn, point, away)) return false;
    if (!lining_up && out_of_reach(w, pawn, delta, goal)) return true;
    // 01238C08..01238C3B ask it for each kind of move, also while he steps aside, but not while he keeps his heading.
    if (!lining_up && state == 1 && !keeps_heading(w, bot, pawn) && pass_node(w, bot, pawn, at, point, away)) return true;
    renew();
    steer(w, bot, pawn, {delta.x / away, delta.y / away, 0.f}, direction(at, aim), dt);
    if (adjusting || !goal || !is_pawn(goal)) return false;
    return away < actor_shape(w, pawn).half_extent.x + actor_shape(w, goal).half_extent.x +
                      .8f * him.number(body::MeleeRange);
}

template<bool toward>
bool poll_move(World& w, Object* bot, float dt) {
    auto mind = brain_of(w, bot);
    auto* pawn = mind.link(brain::Pawn);
    auto* goal = toward ? mind.link(brain::MoveTarget) : nullptr;
    if (!w.is_live(pawn) || (toward && !w.is_live(goal))) return true;
    auto him = body_of(w, pawn);
    const auto renew = [&] { him.renew(), mind.renew(); };
    // 00FA36C4 (PollMoveTo) only reads the timer. 00EFAD60 or
    // TickSpecial in PHYS_None owns the countdown.
    const float left = mind.number(brain::MoveTimer);
    if (left < 0.f && him.byte(body::Physics) != 2) return true;
    if (toward && mind.flag(brain::bPreparingMove)) return false;
    if (mind.flag(brain::bAdjusting)) {
        // 00FA83BC. On the way to a node he also stops stepping aside when his speed leads away from the place at the
        // side, and he is done when the node itself is reached.
        const auto side = mind.place(brain::AdjustLoc);
        const bool there = walk_toward(w, bot, pawn, side, nullptr);
        renew();
        mind.set(brain::bAdjusting, !there);
        if (toward && !w.is_live(goal = mind.link(brain::MoveTarget))) return true;
        if (mind.flag(brain::bAdjusting)) {
            if (!toward || !is_node(goal)) return false;
            const auto at = him.place(body::Location), speed = him.place(body::Velocity);
            if (me_bot_reached(w, pawn, at, place_of(w, goal), goal)) return true;
            if (!((side.z - at.z) * speed.z + (side.y - at.y) * speed.y + (side.x - at.x) * speed.x < 0.f)) return false;
            mind.set(brain::bAdjusting, false);
        }
    }
    const Vec3 target = toward ? destination(w, bot, pawn, goal) : mind.place(brain::Destination);
    if (toward) mind.set(brain::Destination, target);
    if (walk_toward(w, bot, pawn, target, goal)) return true;
    if (!toward) return false;
    renew();
    // 00FA877E: over the place without having reached it, his time runs out faster. Too high above it, with something else
    // than the goal in between, he gives up.
    if (!w.is_live(goal = mind.link(brain::MoveTarget))) return true;
    if (him.byte(body::Physics) != 1) return false;
    const auto at = him.place(body::Location);
    const float x = at.x - target.x, y = at.y - target.y, radius = actor_shape(w, pawn).half_extent.x;
    if (!(radius * radius > y * y + x * x)) return false;
    mind.set(brain::MoveTimer, mind.number(brain::MoveTimer) - him.number(body::AvgPhysicsTime));
    if (!(at.z - target.z > him.number(body::MaxStepHeight) * 2.f + radius)) return false;
    SweepHit under;
    return me_trace::world_ray(pawn, at, target, 0x2286, under, nullptr) && under.time < 1.f && under.actor != goal;
}

// The speed that a runner needs at the end of a roof, and where he must have it. ATdAIController::ShouldForceSpeed (0x011ecc20) and
// GetForcedSpeed (0x011ece30) look in the same order: the link to the target, the first link of the route, the node of a move.
struct Takeoff {
    Vec3 at{};
    float speed = 0;
};

// UTdReachSpec::vf_144 (0x01239f90): the link goes down by a fall. The links of a move say no (0x0123db80).
bool falls_down(Object* spec) {
    return spec && apt::is_a(spec, "TdReachSpec") && !apt::is_a(spec, "TdMoveReachSpec") && (apt::property(spec, "reachFlags").as<int32_t>(PropKind::Int) & 8);
}

// UTdReachSpec::vf_148 (0x0123b7f0): he covers what is left after the edge in the time of the fall.
Takeoff off_the_edge(World& w, Object* spec, float gravity) {
    const Vec3 a = w.get_vec(w.get_object(spec, "Start"), "Location"), b = w.get_vec(endpoint(spec), "Location");
    const float twice = float((double)(a.z - (double)b.z) * -2);
    const float seconds = float(std::sqrt((double)twice / gravity));
    const double x = (double)b.x - a.x, y = (double)b.y - a.y;
    const double root = std::sqrt(y*y + x*x);
    const float span = float(root), edge = w.get_float(spec, "DropOffDistance");
    Vec3 way{float(x), float(y), 0};
    if (root > 1) {
        const float k = 1.f / span;
        way = {k*way.x, way.y*k, 0};
    }
    return {{a.x + edge*way.x, a.y + way.y*edge, edge*way.z + a.z}, (span - edge) / seconds};
}

std::optional<Takeoff> takeoff(World& w, Object* bot, Object* pawn, float gravity) {
    if (!bot || !w.get_bool(pawn, "bCanDoTakedownMoves") || w.get_byte(pawn, "Physics") != 1) return {};
    const auto route = apt::property(bot, "RouteCache");
    const int count = route.array().num;
    if (!count) return {};
    if (auto* path = w.get_object(bot, "CurrentPath"); path && apt::is_a(path, "TdReachSpec")) {
        const auto flat = [](Vec3 a, Vec3 b) {
            const double x = (double)a.x - b.x, y = (double)a.y - b.y;
            return std::sqrt(x*x + y*y);
        };
        const Vec3 start = w.get_vec(w.get_object(path, "Start"), "Location");
        if (flat(w.get_vec(pawn, "Location"), start) - flat(start, w.get_vec(endpoint(path), "Location")) + w.get_float(path, "DropOffDistance") > 200) return {};
    }
    const int state = w.get_byte(pawn, "MovementState");
    if (state == 43 || state == 42 || state == 20) return {};
    auto *anchor = w.get_object(pawn, "Anchor"), *target = w.get_object(bot, "MoveTarget");
    if (anchor && target != anchor)
        if (auto* spec = reach_spec(anchor, target && apt::is_a(target, "NavigationPoint") ? target : nullptr); falls_down(spec))
            return off_the_edge(w, spec, gravity);
    auto *node = route.element(0).object(), *next = count > 1 ? route.element(1).object() : nullptr;
    if (auto* spec = next ? reach_spec(node, next) : nullptr; falls_down(spec)) return off_the_edge(w, spec, gravity);
    // The nodes with a speed: slot 0x36c says yes in 0x01239fa0, 0x012411f0 and 0x01241110, and slot 0x370 gives ForcedSpeed.
    if (!node || !next || !(apt::is_a(node, "TdJumpNode") || apt::is_a(node, "TdMoveNode_WallRun") || apt::is_a(node, "TdMoveNode_Vault")) ||
        w.get_object(node, "Destination") != next) return {};
    return Takeoff{w.get_vec(node, "Location"), w.get_float(node, "ForcedSpeed")};
}

// 0x01232570: slow, fast, slow between two speeds.
float ease(float now, float start, float end, float from, float to) {
    const float t = (now - start) / (end - start), middle = (to - from)*.5f + from;
    if (t - .5f >= 0.f) {
        const float u = (t - .5f)*2.f;
        return middle - (to - middle)*(u - 2.f)*u;
    }
    return (middle - from)*(t*2.f)*(t*2.f) + from;
}

// UReachSpec::IsOnPath (00FA0C30): is a place between the two ends of a link, inside its width.
bool on_link(World& w, Object* spec, Vec3 at, float radius) {
    const Vec3 from = w.get_vec(w.get_object(spec, "Start"), "Location"), to = w.get_vec(endpoint(spec), "Location");
    const Vec3 way = me_safe_normal({to.x - from.x, to.y - from.y, to.z - from.z});
    const auto along = [&](Vec3 v) { return v.z * way.z + v.y * way.y + v.x * way.x; };
    if (!(along(me_safe_normal({from.x - at.x, from.y - at.y, from.z - at.z})) < 0.f) ||
        !(along(me_safe_normal({to.x - at.x, to.y - at.y, to.z - at.z})) > 0.f)) return false;
    const float passed = along({at.x - from.x, at.y - from.y, at.z - from.z});
    const float x = at.x - (from.x + passed * way.x), y = at.y - (from.y + passed * way.y), z = at.z - (from.z + passed * way.z);
    const float reach = float(integer(w, spec, "CollisionRadius")) + radius;
    return z*z + y*y + x*x <= reach * reach;
}

// AController::execMoveToward (00FA7B00): the place he goes to and the links before and after it. A link counts only while
// he is on it; without one the place comes from the links of the leg before.
void take_leg(World& w, Object* bot, Object* pawn, Object* goal) {
    const auto aim = [&] {
        const Vec3 at = destination(w, bot, pawn, goal);
        w.set_vec(bot, "Destination", at);
        w.set_vec(bot, "AdjustLoc", at);
    };
    aim();
    auto* anchor = w.get_object(pawn, "Anchor");
    auto* path = anchor && apt::is_a(goal, "NavigationPoint") ? reach_spec(anchor, goal) : nullptr;
    if (path && !valid_anchor(w, pawn) && !on_link(w, path, w.get_vec(pawn, "Location"), actor_shape(w, pawn).half_extent.x))
        path = nullptr;
    w.set_object(bot, "CurrentPath", path);
    w.set_object(bot, "NextRoutePath", nullptr);
    if (!path) return;
    if (auto* last = w.get_object(bot, "RouteGoal"); last && last != goal) {  // 00FA6560
        const auto& route = object_array(w, bot, "RouteCache");
        auto** nodes = static_cast<Object**>(route.data);
        for (int i = 0; i + 1 < route.num && nodes[i]; ++i) {
            if (nodes[i] != goal) continue;
            if (nodes[i + 1]) w.set_object(bot, "NextRoutePath", reach_spec(goal, nodes[i + 1]));
            break;
        }
    }
    const Vec3 from = w.get_vec(w.get_object(path, "Start"), "Location"), to = w.get_vec(goal, "Location");
    w.set_vec(bot, "CurrentPathDir", me_safe_normal({to.x - from.x, to.y - from.y, to.z - from.z}));
    aim();
}

template<bool toward>
void start_move(Vm& vm, Object* bot, Object* pawn, Object* goal, Vec3 target, Object* focus,
                float offset, bool strafe) {
    auto& w = *vm.world;
    w.set_float(pawn, "DesiredSpeed", w.get_float(pawn, "MaxDesiredSpeed"));
    w.set_bool(pawn, "bReducedSpeed", false);
    w.set_bool(bot, "bAdjusting", false);
    w.set_bool(bot, "bAdvancedTactics", false);
    w.set_object(bot, "MoveTarget", goal);
    w.set_vec(bot, "Destination", target);
    w.set_vec(bot, "AdjustLoc", target);
    w.set_float(pawn, "DestinationOffset", offset);
    w.set_float(pawn, "NextPathRadius", 0.f);
    // The time that he has is for the way to the goal itself (00FA7CE4), not to the side of it.
    const float timeout = toward && apt::is_a(goal, "Pawn") ? 1.2f : move_timeout(w, bot, pawn, minus(target, w.get_vec(pawn, "Location")));
    if (toward) {
        take_leg(w, bot, pawn, goal);
        target = w.get_vec(bot, "Destination");
    } else {
        w.set_object(bot, "CurrentPath", nullptr);
        w.set_object(bot, "NextRoutePath", nullptr);
    }
    if (!w.get_bool(bot, "bIgnoreMovementFocus")) {
        w.set_object(bot, "Focus", focus ? focus : goal);
        if (!focus && !goal) w.set_vec(bot, "FocalPoint", target);
    }
    if (strafe && w.get_bool(pawn, "bCanStrafe")) w.set_bool(bot, "bAdvancedTactics", true);
    w.set_float(bot, "MoveTimer", timeout);
    if (auto* path = w.get_object(bot, "CurrentPath"); path && apt::is_a(path, "TdReachSpec"))
        me_prepare_bot_path(w, bot, pawn, path, goal);
    auto& sf = vm.state_of(bot);
    sf.latent_id = toward ? 503 : 501;
    sf.latent = [&w, bot](float dt) { return poll_move<toward>(w, bot, dt); };
    if (!toward || !w.get_bool(bot, "bPreparingMove")) walk_toward(w, bot, pawn, target, goal);
}

void td_move_to(Vm& vm, Frame& f, Object* bot, uint8_t*) {
    Vec3 dest{};
    vm.get_struct(f, &dest, sizeof dest);
    auto* focus = vm.get_object(f);
    const bool walk = vm.get_bool(f);
    const bool supplied = vm.last_parm_given();
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(bot, "Pawn");
    if (!w.is_live(pawn)) return;
    if (supplied && walk != w.get_bool(pawn, "bIsWalking"))
        set_walking(w, pawn, walk);
    start_move<false>(vm, bot, pawn, nullptr, dest, focus, 0.f, false);
}

void td_controller_move_to(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    // 011E7DA0 runs both script callbacks before execMoveTo reads its arguments.
    auto& w = *vm.world;
    w.event(bot, "ClearMovementFlags");
    w.event(bot, "ClearRouteCache");
    w.set_bool(bot, "bFirstDestination", true);
    if (auto* pawn = w.get_object(bot, "Pawn"))
        w.set_vec(bot, "StartingLocation", w.get_vec(pawn, "Location"));
    td_move_to(vm, f, bot, result);
}

}  // namespace

namespace {

// 011FA870. The way round that keeps the side the animation turns to.
int turn_left_to_do(int yaw, int before) {
    const int turn = MeBotTurn::wrap(yaw), side = (before > 0) - (before < 0);
    if (std::abs(turn) <= 0x4000 || side == (turn > 0) - (turn < 0)) return turn;
    return turn + (turn >= 0 ? -65536 : 65536);
}

// 011E9710. The way he can run before a turn: the angle is in radians, and the PC compares the next leg with the way back,
// so a straight route counts as far as its first node only.
double remaining_path(World& w, Object* bot, float angle) {
    const auto flat = [](Vec3 a, Vec3 b) {
        const double x = double(a.x) - b.x, y = double(a.y) - b.y;
        return detmath::sqrt(x*x + y*y);
    };
    const auto& route = object_array(w, bot, "RouteCache");
    auto** nodes = static_cast<Object**>(route.data);
    const Vec3 at = w.get_vec(w.get_object(bot, "Pawn"), "Location"), end = w.get_vec(bot, "MovePoint");
    auto* goal = w.get_object(bot, "MoveGoal");
    const bool point = end.x || end.y || end.z;
    if (!route.num) return goal ? flat(at, w.get_vec(goal, "Location")) : point ? flat(at, end) : 0.;
    const float limit = float(std::cos(double(angle)));
    double length = 0.;
    Vec3 from = at, before{};
    for (int i = 0; i <= route.num; ++i) {
        if (i == route.num && (goal || !point)) break;
        const Vec3 to = i == route.num ? end : w.get_vec(nodes[i], "Location");
        float same = 1.f;
        if (i) {
            const Vec3 on = me_safe_normal({to.x - from.x, to.y - from.y, to.z - from.z});
            const Vec3 back = me_safe_normal({before.x - from.x, before.y - from.y, before.z - from.z});
            same = back.z * on.z + back.y * on.y + back.x * on.x;
        }
        if (limit > same) break;
        length += flat(from, to);
        if (i < route.num && w.get_bool(nodes[i], "bIsSpecialMove")) break;
        before = from;
        from = to;
    }
    return length;
}

void td_enough_space(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    const float needed = vm.get_float(f);
    vm.finish(f);
    if (result) put_bool(result, remaining_path(*vm.world, bot, 70.f) > needed);
}

void td_remaining_path(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    const float angle = vm.get_float(f);
    vm.finish(f);
    const float length = float(remaining_path(*vm.world, bot, angle));
    if (result) std::memcpy(result, &length, sizeof length);
}

}  // namespace

void me_tick_bot_gait(World& w, Object* pawn, Object* move, float dt) {
    auto* bot = w.get_object(pawn, "myController");
    const auto state = w.get_byte(pawn, "MovementState");
    const char *clock = "TimeIntoRotation", *length = "RotationTime";
    if (state == 41) {
        // 011FDFD0. Until his foot is in place, he goes on the way he moves,
        // which is not the way his body faces when his walk was cut short.
        if (!w.get_bool(move, "bStopAnimationStarted")) {
            stride_along(w, bot, pawn, w.get_vec(pawn, "VelocityDir"), integer(w, pawn, "DeltaRotation"), dt);
            return;
        }
    } else if (state == 42 || state == 43) {
        // 0120B3B0. The turn ends toward the place he goes to now.
        clock = "TimeIntoAnimation";
        length = "AnimationLength";
        Vec3 to{};
        w.event_parms(bot, "GetMoveToDestination", {}, [&](Function* fn, const uint8_t* args) {
            std::memcpy(&to, args + fn->return_prop->offset, sizeof to);
        });
        const auto at = w.get_vec(pawn, "Location");
        auto wanted = w.get_rot(move, "WantedRotation");
        const int yaw = MeBotTurn::yaw_of({to.x - at.x, to.y - at.y, 0});
        if (std::abs(MeBotTurn::wrap(wanted.yaw - yaw)) < 2000) {
            wanted.yaw = yaw;
            w.set_rot(move, "WantedRotation", wanted);
            const int body = integer(w, move, "DeltaPawnRotationYaw");
            set_int(w, move, "DeltaPawnRotationYaw",
                    turn_left_to_do(yaw - integer(w, move, "InitialPawnRotationYaw"), body));
            int legs = turn_left_to_do(yaw - integer(w, move, "InitialLegRotationYaw"),
                                       integer(w, move, "DeltaLegRotationYaw"));
            if (!w.get_bool(pawn, "bGoingForward")) legs += legs >= 0 ? -32768 : 32768;
            set_int(w, move, "DeltaLegRotationYaw", legs);
            const int track = MeBotTurn::wrap(integer(w, move, "AnimationTurnAngle") + yaw);
            w.event_parms(pawn, "UpdateLegToWorldMatrix", [&](Function* fn, uint8_t* args) {
                for (auto* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Int)
                        std::memcpy(args + p->offset, &track, sizeof track);
            });
        }
    } else if (state == 44) {
        // 0120B770. What the clip lacks of the turn, at a steady rate.
        if (!w.get_bool(pawn, "bIsUsingRootRotation")) return;
        auto turned = w.get_rot(pawn, "Rotation");
        turned.yaw += ue_trunc(w.get_float(move, "RotationCompensationRate") * dt * kUnitsPerDegree);
        w.set_rot(pawn, "Rotation", turned);
        set_int(w, pawn, "LegRotation", turned.yaw);
        return;
    } else {
        return;
    }
    const float elapsed = w.get_float(move, clock) + dt, duration = w.get_float(move, length);
    w.set_float(move, clock, elapsed);
    if (!(duration > 0.f)) return;
    const float t = elapsed / duration;
    if (w.get_bool(move, "bUseLegRotation"))
        set_int(w, pawn, "LegRotation", ue_trunc(t * integer(w, move, "DeltaLegRotationYaw") +
                                                 integer(w, move, "InitialLegRotationYaw")));
    if (w.get_bool(move, "bUsePawnRotation")) {
        auto turned = w.get_rot(pawn, "Rotation");
        turned.yaw = ue_trunc(t * integer(w, move, "DeltaPawnRotationYaw") +
                              integer(w, move, "InitialPawnRotationYaw"));
        w.set_rot(pawn, "Rotation", turned);
    }
}

bool me_link_closed(World& w, Object* pawn, Object* spec, Object* goal) {
    auto* start = w.get_object(pawn, "Anchor");
    const Travel travel(w, w.get_object(pawn, "Controller"), pawn, start, goal, w.get_vec(goal, "Location"));
    const NodeFields named(nullptr);
    Leaving leaving{nullptr, start, named, named, false};
    return travel.cost(spec, SpecFields(nullptr), leaving, goal, named) >= kBlocked;
}

Vec3 me_corner_destination(World& w, Object* bot, Object* pawn, Object* goal) {
    const Vec3 at = w.get_vec(goal, "Location");
    auto *path = w.get_object(bot, "CurrentPath"), *next = w.get_object(bot, "NextRoutePath");
    auto *start = next ? w.get_object(next, "Start") : nullptr, *end = next ? endpoint(next) : nullptr;
    if (!path || !start || !end || ((integer(w, path, "reachFlags") | integer(w, next, "reachFlags")) & 8) ||
        !w.get_bool(path, "bCanCutCorners") || !w.get_bool(next, "bCanCutCorners") ||
        w.get_bool(goal, "bSpecialMove") || w.get_bool(goal, "bIsSpecialMove") || w.get_bool(end, "bIsSpecialMove") ||
        (w.get_bool(goal, "bCollideActors") && w.get_bool(goal, "bMustTouchToReach")) ||
        w.get_byte(pawn, "Physics") == 10) return at;
    const float room = float(integer(w, path, "CollisionRadius")) - actor_shape(w, pawn).half_extent.x;
    if (!(room > 0.f)) return at;
    const Vec3 from = w.get_vec(start, "Location"), to = w.get_vec(end, "Location");
    const Vec3 leave = me_safe_normal({to.x - from.x, to.y - from.y, 0.f}, true);
    return {at.x + leave.x * room, at.y + leave.y * room, at.z};
}

// APawn::vf_334 (00F2E3C0). While he steps aside the goal is only a place.
bool me_bot_reached(World& w, Object* pawn, Vec3 at, Vec3 point, Object* goal) {
    auto* bot = goal ? body_of(w, pawn).link(body::Controller) : nullptr;
    return reached(w, pawn, at, point, bot && brain_of(w, bot).flag(brain::bAdjusting) ? nullptr : goal);
}

bool me_bot_anchor_valid(World& w, Object* pawn, Vec3 at) { return valid_anchor(w, pawn, at); }

bool me_bot_reached_destination(World& w, Object* pawn, Object* goal, const Vec3* where) {
    if (!w.is_live(goal)) return false;
    const auto actors = apt::property(pawn, "Touching");
    for (int i = 0; i < actors.array().num; ++i)
        if (actors.element(i).object() == goal) return true;
    // 00EAE79A skips the MustTouch gate on non-colliding path nodes.
    if (w.get_bool(goal, "bCollideActors") && w.get_bool(pawn, "bCollideActors") &&
        w.get_bool(goal, "bMustTouchToReach")) return false;
    const auto point = where ? *where : w.get_vec(goal, "Location");
    if (!reached(w, pawn, point, goal)) return false;
    if (is_node(goal)) me_set_bot_anchor(w, pawn, goal);
    return true;
}

// ATdBotPawn::vf_410 (0x01233c10), after the velocity of every pawn: a runner comes to the edge with the speed of his jump.
Vec3 me_runner_velocity(World& w, Object* pawn, Vec3 v, float now, float gravity) {
    const auto edge = takeoff(w, w.get_object(pawn, "myController"), pawn, gravity);
    const bool started = w.get_bool(pawn, "bIsAccelerating");
    if (!edge) {
        if (started) w.set_bool(pawn, "bIsAccelerating", false);
        return v;
    }
    const auto kept = apt::property(pawn, "InterpolationInformation");
    const auto field = [&](const char* name) -> float& {
        const auto at = kept.field(name);
        if (!at.data || at.property->pk != PropKind::Float) throw std::runtime_error("TdBotPawn.InterpolationInformation has another shape");
        return *reinterpret_cast<float*>(const_cast<uint8_t*>(at.data));
    };
    if (!started) {
        w.set_bool(pawn, "bIsAccelerating", true);
        const Vec3 at = w.get_vec(pawn, "Location");
        const double x = (double)edge->at.x - at.x, y = (double)edge->at.y - at.y;
        const float speed = w.get_float(pawn, "VelocityMagnitude2D");
        const float seconds = float(std::sqrt(y*y + x*x) / (((double)speed + edge->speed)*.5f));
        field("StartTime") = now;
        field("EndTime") = float((double)now + seconds);
        field("StartValue") = speed;
        field("EndValue") = edge->speed;
        field("Value") = speed;
    }
    const float goal = field("EndValue");
    const float step = ease(now, field("StartTime"), field("EndTime"), field("StartValue"), goal);
    if (std::fabs((double)goal - step) < std::fabs((double)goal - field("Value"))) field("Value") = step;
    const float speed = field("Value");
    const Vec3 way = me_safe_normal(v);
    return {way.x*speed, way.y*speed, way.z*speed};
}

void me_start_move_toward(Vm& vm, Object* controller, Object* pawn, Object* goal,
                          Object* focus, float offset, bool strafe) {
    start_move<true>(vm, controller, pawn, goal, vm.world->get_vec(goal, "Location"), focus, offset, strafe);
}

void register_me_path_natives(Vm& vm) {
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"Engine.Controller.ActorReachable", td_actor_reachable},
        {"Engine.Controller.MoveTo", td_move_to},
        {"Engine.Pawn.ReachedPoint", td_reached_point},
        {"Engine.Controller.FindPathTo", td_find_path<false>},
        {"Engine.Controller.FindPathToward", td_find_path<true>},
        {"Engine.NavigationPoint.GetReachSpecTo", td_reach_spec},
        {"Engine.NavigationPoint.Occupy", td_occupy<true>},
        {"Engine.NavigationPoint.Unoccupy", td_occupy<false>},
        {"Engine.NavigationPoint.Usage", td_usage},
        {"TdGame.TdAIController.UpdateCurrentRouteDist", td_update_distance},
        {"TdGame.TdAIController.EnoughSpaceForStartMove", td_enough_space},
        {"TdGame.TdAIController.CheckRemainingPathLength", td_remaining_path},
        {"TdGame.TdAIController.IsForcedToWalkToNextNode", td_forced_walk},
        {"TdGame.TdAIController.TdMoveTo", td_controller_move_to},
    };
    for (auto& entry : entries)
        if (!vm.register_native(entry.path, entry.fn))
            throw std::runtime_error(std::string("missing PC declaration: ") + entry.path);
}

}  // namespace amr
