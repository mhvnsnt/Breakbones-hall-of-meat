// The walk of the pedestrians. The spawner holds the numbers, each of them is one actor without a controller.
#include "crowd.h"

#include "actor_collision.h"
#include "animtree.h"
#include "detmath.h"
#include "kismet.h"
#include "player.h"
#include "me_navigation.h"
#include "me_parkour.h"
#include "me_path_fields.h"
#include "me_trace.h"
#include "skelmesh.h"
#include "vm.h"
#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace amr {
bool crowd_on = std::getenv("ME_CROWD") != nullptr;
bool crowd_slow = std::getenv("ME_CROWD_SLOW") != nullptr;
bool crowd_walk_only = std::getenv("ME_CROWD_WALK_ONLY") != nullptr;
CrowdCheck crowd_check;

namespace {
using X = double;  // x87, at 53 bits
using path::Field;

struct AgentRow {
    explicit AgentRow(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    Field physics{type, "Physics"}, role{type, "Role"}, at{type, "Location"}, velocity{type, "Velocity"}, rotation{type, "Rotation"},
        life{type, "LifeSpan"}, seen{type, "LastRenderTime"}, collides{type, "bCollideActors"}, spawner{type, "Spawner"}, state{type, "AgentState"}, action_end{type, "EndActionTime"},
        action_next{type, "NextActionTime"}, damping{type, "VelDamping"}, turn{type, "ToTargetRot"}, turning{type, "bRotateToTargetRot"},
        near_before{type, "bHadNearbyTarget"}, height_known{type, "bTargetZPosInitialized"}, goal{type, "CurrentMoveTargetPos"},
        rise{type, "InterpZTranslation"}, mesh{type, "SkeletalMeshComponent"}, speed_blend{type, "SpeedBlendNode"},
        action_blend{type, "ActionBlendNode"}, action_clip{type, "ActionSeqNode"}, traces{type, "ConformTraceFrameCount"},
        searches{type, "AwareUpdateFrameCount"}, others{type, "NearbyAgents"}, way{type, "NearestPath"},
        pivot{type, "PrePivot"}, scale{type, "DrawScale"}, scales{type, "DrawScale3D"}, hidden{type, "bHidden"};
};

struct SpawnerRow {
    explicit SpawnerRow(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    Field to_bsp{type, "bConformToBSP"}, to_world{type, "bConformToWorld"}, trace{type, "ConformTraceDist"}, trace_every{type, "ConformTraceInterval"},
        attractors{type, "AssignedMoveTargets"}, node_class{type, "CrowdNodeClass"}, aware{type, "AwareRadius"}, aware_every{type, "AwareUpdateInterval"},
        avoid{type, "AvoidOtherStrength"}, avoid_radius{type, "AvoidOtherRadius"}, match{type, "MatchVelStrength"}, to_path{type, "ToPathStrength"},
        along_path{type, "FollowPathStrength"}, path_distance{type, "PathDistance"}, to_attractor{type, "ToAttractorStrength"},
        action_time{type, "ActionDuration"}, action_pause{type, "ActionInterval"}, target_pause{type, "TargetActionInterval"},
        actions{type, "ActionAnimNames"}, target_actions{type, "TargetActions"}, blend_time{type, "ActionBlendTime"}, action_delay{type, "ReActionDelay"},
        turn_speed{type, "RotateToTargetSpeed"}, speed_start{type, "SpeedBlendStart"}, speed_end{type, "SpeedBlendEnd"}, yaw_rate{type, "MaxYawRate"},
        members{type, "SpawnedList"};
};

struct AttractorRow {
    explicit AttractorRow(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    Field at{type, "Location"}, attraction{type, "Attraction"}, on{type, "bAttractorEnabled"}, falloff{type, "bAttractionFalloff"},
        acts{type, "bActionAtThisAttractor"}, kills{type, "bKillWhenReached"}, action_scale{type, "ActionRadiusScale"},
        cylinder{type, "CylinderComponent"}, kill_distance{type, "KillDist"}, target{type, "ActionTarget"};
};

struct MeshRow {
    explicit MeshRow(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    Field mesh{type, "SkeletalMesh"}, shift{type, "Translation"}, turn{type, "Rotation"}, scale{type, "Scale"}, scales{type, "Scale3D"},
        root_motion{type, "RootMotionMode"}, materials{type, "Materials"}, hidden{type, "HiddenGame"};
};

struct CylinderRow {
    explicit CylinderRow(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    Field radius{type, "CollisionRadius"};
};

struct ClipRow {
    explicit ClipRow(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    Field root{type, "RootBoneOption"};
};

struct ClockRow {
    explicit ClockRow(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    Field now{type, "TimeSeconds"};
};

// How the mesh of a member sits on him: all that his box is made of but his place and his turn.
struct Pose {
    Vec3 shift{}, scales{}, pivot{}, own_scales{};
    Rot3 turn{};
    float scale = 0.f, own_scale = 0.f;
};
// What stays the same from one tick to the next about a member.
struct Member {
    Object* component = nullptr;
    Object* mesh = nullptr;
    Pose pose;
    Vec3 centre{}, axes[3]{};  // of the box, before his turn
    float reach = 0.f;         // no part of the box is farther from him, on any axis
    bool turned = false;       // the two below are for this turn of his: most of the time he walks straight on
    Rot3 turn{};
    Vec3 middle{}, half{};
    float seen = -1.f;         // the time of his own last step
    CrowdLinks links;
};
struct Seat {
    Object* agent = nullptr;
    Member* member = nullptr;
    // Where he keeps his place and his mesh, looked for once.
    const uint8_t* props = nullptr;
    const Vec3* at = nullptr;
    Object* const* mesh = nullptr;
};

struct Seats {  // of one spawner, in the order of its list
    Object* spawner = nullptr;
    std::vector<Seat> seats;
};

struct Rows {
    uint64_t generation = 0;
    path::Rows<AgentRow> agent{false};
    path::Rows<SpawnerRow> spawner{false};
    path::Rows<AttractorRow> attractor{false};
    path::Rows<ClockRow> clock{false};
    path::Rows<MeshRow> mesh{false};
    path::Rows<CylinderRow> cylinder{false};
    path::Rows<ClipRow> clip{false};
    std::unordered_map<Object*, Member> members;
    std::vector<Seats> seats;           // in the order of the spawners
    float now = -1.f, before = -1.f;    // this tick and the last one
    // The eye of the player in this tick, and the cone around all that he sees.
    bool watched = false;
    Vec3 eye{}, ahead{}, player{};
    float cosine = -1.f;
};
// A new world has new classes.
Rows& rows() {
    static Rows all;
    if (all.generation != class_generation()) {
        all = Rows{};
        all.generation = class_generation();
    }
    return all;
}

template<class T> T value(const Field& f, const Object* o) { return f.prop ? f.at<T>(o) : T{}; }
bool on(const Field& f, const Object* o) { return f.prop && (f.at<uint32_t>(o) & f.mask); }
void put_on(World& w, const Field& f, Object* o, bool yes) { if (f.prop) f.set_flag<true>(w, o, yes); }
template<class T> void put(const Field& f, Object* o, const T& v) { if (f.prop) std::memcpy(o->props + f.offset, &v, sizeof v); }
const ScriptArray& array(const Field& f, const Object* o) {
    static const ScriptArray none{};
    return f.prop ? *reinterpret_cast<const ScriptArray*>(o->props + f.offset) : none;
}

float square(Vec3 v) { return (v.x * v.x + v.y * v.y) + v.z * v.z; }
int32_t short_way(int32_t angle) { return angle > 0x8000 ? angle - 0x10000 : angle < -0x8000 ? angle + 0x10000 : angle; }

float crowd_time(World& w) { return value<float>(rows().clock(w.world_info()).now, w.world_info()); }

// FRawDistributionFloat::GetValue (0x01169eb0) at 0. The defaults hold no table, only an object.
float crowd_draw(World& w, Object* spawner, const char* name) {
    auto* object = apt::property(spawner, name).field("Distribution").object();
    if (!object) return 0.f;
    if (!w.prop_of(object, "Max")) return w.get_float(object, "Constant");
    // 0x00de0bc0, with the random of the PC for effects.
    static uint32_t seed = 0;
    seed = seed * 0x0bb38435u + 0x3619636bu;
    const uint32_t bits = (seed & 0x7fffffu) | 0x3f800000u;
    float r;
    std::memcpy(&r, &bits, sizeof r);
    const float high = w.get_float(object, "Max");
    return float((r - X(int(r))) * (X(w.get_float(object, "Min")) - high) + high);
}

void crowd_blend(World& w, Object* node, float target, float seconds) {
    if (auto* tree = animtree_runtime_for_object(w, node)) tree->set_blend(node, target, seconds);
}
void crowd_play(World& w, Object* node, Name clip) {
    auto* tree = animtree_runtime_for_object(w, node);
    if (!tree) return;
    tree->set_anim(node, clip);
    tree->play_anim(node, false, 1.f, true, 0.f, true);
}
// The clip of an action moves nothing any more: RBA_Default on three axes, and RMM_Ignore.
void crowd_free_root(Object* clip, Object* mesh) {
    if (const auto& root = rows().clip(clip).root; root.prop) std::memset(clip->props + root.offset, 0, 3);
    if (mesh) put<uint8_t>(rows().mesh(mesh).root_motion, mesh, 2);
}
void crowd_effect(World& w, Object* agent, Vec3 target) {
    w.event_parms(agent, "SpawnActionEffect", [&](Function* f, uint8_t* p) {
        if (auto* arg = f->find_prop(names().make("ActionTarget"))) std::memcpy(p + arg->offset, &target, sizeof target);
    }, {});
}
// MoveActor (0x00c12050). A pedestrian blocks nobody and has bCollideWorld off: nothing stops him.
void crowd_move(World& w, Object* agent, Vec3 delta, Rot3 turn) {
    const auto& a = rows().agent(agent);
    const Vec3 at = value<Vec3>(a.at, agent);
    w.set_vec(agent, "Location", {at.x + delta.x, at.y + delta.y, at.z + delta.z});
    w.set_rot(agent, "Rotation", turn);
}
void crowd_turn(World& w, Object* agent, Rot3 turn) { w.set_rot(agent, "Rotation", turn); }

// The box around the mesh of a member, as its component holds it.
struct SlowBody {
    Object* mesh = nullptr;
    Vec3 at{}, lo{}, hi{};
    Rot3 turn{};
};
const SlowBody& slow_body(World& w, Object* agent, const AgentRow& a) {
    static std::unordered_map<Object*, SlowBody> bodies;
    if (bodies.size() > 256) bodies.clear();
    auto& body = bodies[agent];
    auto* component = value<Object*>(a.mesh, agent);
    auto* mesh = component ? w.get_object(component, "SkeletalMesh") : nullptr;
    const Vec3 at = value<Vec3>(a.at, agent);
    const Rot3 turn = value<Rot3>(a.rotation, agent);
    if (body.mesh == mesh && mesh && !std::memcmp(&body.at, &at, sizeof at) && !std::memcmp(&body.turn, &turn, sizeof turn)) return body;
    body = {mesh, at, at, at, turn};
    const auto* box = mesh ? animtree_mesh_box(w.linker(), mesh) : nullptr;
    if (!box) return body;
    Vec3 centre = box->origin, half{};
    const Vec3 e = box->extent;
    if (!animtree_component_to_world(w, component, agent, &centre)) return body;
    for (Vec3 axis : {Vec3{e.x, 0, 0}, Vec3{0, e.y, 0}, Vec3{0, 0, e.z}}) {
        animtree_component_to_world(w, component, agent, &axis, true);
        half = {half.x + std::fabs(axis.x), half.y + std::fabs(axis.y), half.z + std::fabs(axis.z)};
    }
    body.lo = {centre.x - half.x, centre.y - half.y, centre.z - half.z};
    body.hi = {centre.x + half.x, centre.y + half.y, centre.z + half.z};
    return body;
}

Pose pose_of(Object* agent, const AgentRow& a, Object* component, const MeshRow& m) {
    return {value<Vec3>(m.shift, component), value<Vec3>(m.scales, component), value<Vec3>(a.pivot, agent), value<Vec3>(a.scales, agent),
            value<Rot3>(m.turn, component), value<float>(m.scale, component), value<float>(a.scale, agent)};
}
Vec3 plus(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 scaled(Vec3 p, Vec3 axes, float scale) { return {p.x * axes.x * scale, p.y * axes.y * scale, p.z * axes.z * scale}; }

// A member and the part of his box that his walk does not change. The steps are those of animtree_component_to_world, in
// the same order, so the box has the same bits. False: he has no mesh, or it hangs on another one.
bool settle(World& w, Object* agent, const AgentRow& a, Member& m) {
    auto* component = value<Object*>(a.mesh, agent);
    if (!component) return m.mesh = nullptr, false;
    const auto& row = rows().mesh(component);
    auto* mesh = value<Object*>(row.mesh, component);
    if (!mesh || w.skeletal_attachment(component).parent) return m.mesh = nullptr, false;
    const Pose pose = pose_of(agent, a, component, row);
    if (m.component == component && m.mesh == mesh && !std::memcmp(&m.pose, &pose, sizeof pose)) return true;
    const auto* box = animtree_mesh_box(w.linker(), mesh);
    if (!box) return m.mesh = nullptr, false;
    m.component = component;
    m.mesh = mesh;
    m.pose = pose;
    m.turned = false;
    const auto on_him = quat_from_rot(pose.turn);
    m.centre = scaled(minus(plus(quat_rotate(on_him, scaled(box->origin, pose.scales, pose.scale)), pose.shift), pose.pivot), pose.own_scales, pose.own_scale);
    const Vec3 e = box->extent;
    float longest = std::sqrt(square(m.centre));
    for (int k = 0; k < 3; ++k) {
        const Vec3 side{k == 0 ? e.x : 0.f, k == 1 ? e.y : 0.f, k == 2 ? e.z : 0.f};
        m.axes[k] = scaled(quat_rotate(on_him, scaled(side, pose.scales, pose.scale)), pose.own_scales, pose.own_scale);
        longest += std::sqrt(square(m.axes[k]));
    }
    m.reach = longest * 1.001f + 1.f;  // more than all the roundings
    return true;
}

float outside(Vec3 lo, Vec3 at, Vec3 hi) {
    const auto beyond = [](float low, float x, float high) { return low > x ? x - low : x > high ? x - high : 0.f; };
    return square({beyond(lo.x, at.x, hi.x), beyond(lo.y, at.y, hi.y), beyond(lo.z, at.z, hi.z)});
}
bool slow_touches(World& w, Object* other, Vec3 at, float most) {
    const auto& row = rows().agent(other);
    if (!on(row.collides, other)) return false;
    const auto& body = slow_body(w, other, row);
    return most >= outside(body.lo, at, body.hi);
}

// ActorRadiusCheck (0x0102d620, 0x0102c540): the box of a component comes within the radius, here its square.
bool crowd_touches(World& w, Object* other, Member& m, Vec3 at, float most) {
    const auto& row = rows().agent(other);
    if (!on(row.collides, other)) return false;
    if (!settle(w, other, row, m)) return slow_touches(w, other, at, most);
    const Rot3 now = value<Rot3>(row.rotation, other);
    if (!m.turned || std::memcmp(&m.turn, &now, sizeof now)) {
        const auto turn = quat_from_rot(now);
        m.middle = quat_rotate(turn, m.centre);
        m.half = {};
        for (const Vec3& side : m.axes) {
            const Vec3 axis = quat_rotate(turn, side);
            m.half = {m.half.x + std::fabs(axis.x), m.half.y + std::fabs(axis.y), m.half.z + std::fabs(axis.z)};
        }
        m.turn = now;
        m.turned = true;
    }
    const Vec3 centre = plus(m.middle, value<Vec3>(row.at, other));
    return most >= outside(minus(centre, m.half), at, plus(centre, m.half));
}

// The PC asks the octree of all actors and keeps the members of a crowd, whoever their spawner is. We hold those in the
// lists of the spawners. Each tick all of them ask, and nearly all the others are too far for any turn of their box: his
// place alone says it. The reach of a member who has not made a step in this tick or the last one is not trusted.
void crowd_near(World& w, Object* agent, Vec3 at, float radius, std::vector<Object*>& found) {
    auto* kismet = w.kismet();
    if (!kismet) return;
    const float most = radius * radius;
    auto& all = rows();
    const auto& crowds = kismet->crowds();
    if (all.seats.size() != crowds.size()) all.seats.resize(crowds.size());
    for (size_t k = 0; k < crowds.size(); ++k) {
        auto* spawner = crowds[k];
        const auto& list = array(all.spawner(spawner).members, spawner);
        if (!list.num) continue;
        if (all.seats[k].spawner != spawner) all.seats[k] = {spawner, {}};
        auto& seats = all.seats[k].seats;
        if (seats.size() != size_t(list.num)) seats.resize(size_t(list.num));
        for (int i = 0; i < list.num; ++i) {
            auto* other = static_cast<Object**>(list.data)[i];
            if (!other || other == agent) continue;
            auto& seat = seats[size_t(i)];
            if (seat.agent != other || seat.props != other->props) {
                const auto& row = all.agent(other);
                seat = {other, &all.members[other], other->props};
                if (other->props && row.at.prop && row.mesh.prop) {
                    seat.at = reinterpret_cast<const Vec3*>(other->props + row.at.prop->offset);
                    seat.mesh = reinterpret_cast<Object* const*>(other->props + row.mesh.prop->offset);
                }
            }
            const Member& m = *seat.member;
            if (m.mesh && (m.seen == all.now || m.seen == all.before) && seat.at) {
                const float reach = m.reach + radius;
                if ((std::fabs(seat.at->x - at.x) > reach || std::fabs(seat.at->y - at.y) > reach || std::fabs(seat.at->z - at.z) > reach) &&
                    *seat.mesh == m.component) continue;
            }
            if (w.is_live(other) && crowd_touches(w, other, *seat.member, at, most)) found.push_back(other);
        }
    }
}
void slow_near(World& w, Object* agent, Vec3 at, float radius, std::vector<Object*>& found) {
    auto* kismet = w.kismet();
    if (!kismet) return;
    for (auto* spawner : kismet->crowds()) {
        const auto& list = array(rows().spawner(spawner).members, spawner);
        for (int i = 0; i < list.num; ++i)
            if (auto* other = static_cast<Object**>(list.data)[i]; other && other != agent && w.is_live(other) && slow_touches(w, other, at, radius * radius))
                found.push_back(other);
    }
}
// Our own rule, not the PC's: he whom nobody sees walks one tick in four, four times as far.
constexpr int kUnseenTicks = 4;
constexpr float kUnseenDistance = 2000.f;  // 20 m
constexpr float kViewMargin = 500.f;       // more than the drawing adds around a person
void crowd_clock(World& w) {
    auto& all = rows();
    const float now = crowd_time(w);
    if (now == all.now) return;
    all.before = all.now;
    all.now = now;
    if (all.members.size() > 512) all.seats.clear(), all.members.clear();  // most of them have left
    PlayerCameraPOV view;
    auto* player = w.local_player();
    all.watched = player && player->camera_pov(&view);
    if (!all.watched) return;
    all.eye = view.location;
    auto* pawn = w.get_object(player->controller(), "Pawn");
    all.player = pawn ? w.get_vec(pawn, "Location") : view.location;
    float ahead[3];
    rot_to_vector(view.rotation.pitch, view.rotation.yaw, ahead);
    all.ahead = {ahead[0], ahead[1], ahead[2]};
    // The corner of a picture of 16 to 9, and ten degrees.
    const float side = detmath::tan(std::min(view.fov, 150.f) * (3.14159265f / 360.f));
    all.cosine = detmath::cos(detmath::atan(side * 1.1474f) + .1745f);
}
// The number of his spawn, as far as four needs it: the last two digits of CrowdAgent_123. World::spawn writes it into
// the text of the name.
uint32_t crowd_number(const Object* agent) {
    const auto text = names().view(agent->name.index);
    const size_t n = text.size();
    return n < 2 ? 0 : uint32_t(text[n - 1] - '0') + 10 * uint32_t(text[n - 2] == '_' ? 0 : text[n - 2] - '0');
}
// Nobody can see him make a long step: he is far, out of the view, and no picture of the last second had him. The last
// one holds for any camera. Those who are laid on the ground count their ticks, so they make all of them.
bool crowd_unseen(World& w, Object* spawner, const AgentRow& a, Object* agent) {
    const auto& all = rows();
    if (crowd_slow || crowd_check.on || !all.watched || value<float>(a.seen, agent) > all.now - 1.f) return false;
    const auto& s = rows().spawner(spawner);
    if (on(s.to_world, spawner) || on(s.to_bsp, spawner) || value<int32_t>(s.aware_every, spawner) > 1) return false;
    const Vec3 at = value<Vec3>(a.at, agent);
    const auto from = [&](Vec3 p) { return Vec3{at.x - p.x, at.y - p.y, at.z - p.z}; };
    const Vec3 d = from(all.eye);
    const float far = square(d);
    if (far < kUnseenDistance * kUnseenDistance || square(from(all.player)) < kUnseenDistance * kUnseenDistance) return false;
    return d.x * all.ahead.x + d.y * all.ahead.y + d.z * all.ahead.z + kViewMargin < all.cosine * std::sqrt(far);
}
// He makes a step: what the others may trust about him in this tick and the next.
Member& crowd_member(World& w, Object* agent, const AgentRow& a) {
    auto& all = rows();
    crowd_clock(w);
    auto& m = all.members[agent];
    settle(w, agent, a, m);
    m.seen = all.now;
    return m;
}

enum class Ground { None, Hit, Kill, Die };
// The line of a spawner that lays its people on the ground.
Ground crowd_ground(World& w, Object* agent, Vec3 from, Vec3 to, uint32_t flags, float& time, float& height) {
    SweepHit floor;
    const bool lands = me_trace::world_ray(agent, from, to, flags, floor);
    ActorLineTrace policy{agent, ActorTraceTargets::World};
    policy.physics_volumes = true;
    policy.flags = flags;
    static auto* volume = static_cast<Class*>(nullptr);
    static uint64_t generation = 0;
    if (!volume || generation != class_generation()) volume = w.linker().find_class("Engine.PhysicsVolume"), generation = class_generation();
    // The loop of the PC (0x00fbfdf0) steps through its list but reads the first hit each time: only that one counts.
    // A volume without pain in front of the floor hides the floor.
    const CollisionHit* first = nullptr;
    const auto hits = actor_trace_hits(w, agent, from, to, {}, false, &policy);
    for (const auto& hit : hits)
        if (hit.actor && volume && hit.actor->is_a(volume) && !(lands && hit.time > floor.time) && (!first || hit.time < first->time)) first = &hit;
    if (first) {
        if (!w.get_bool(first->actor, "bPainCausing")) return Ground::None;
        return w.get_bool(first->actor, "bCrowdAgentsPlayDeathAnim") ? Ground::Die : Ground::Kill;
    }
    if (!lands || !(floor.time < 1.f)) return Ground::None;
    time = floor.time;
    height = floor.location.z;
    return Ground::Hit;
}
void crowd_die(World& w, Object* agent) { w.event(agent, "PlayDeath"); }

// 0x00fbcbe0
bool has(const std::vector<Vec3>& places, Vec3 at) {
    return std::any_of(places.begin(), places.end(), [&](const Vec3& p) {
        constexpr X most = 1e-4f;
        return most > std::fabs(X(p.x) - at.x) && most > std::fabs(X(p.y) - at.y) && most > std::fabs(X(p.z) - at.z);
    });
}

// 0x00fbc880
void start_action(World& w, Object* spawner, const SpawnerRow& s, Object* agent, const AgentRow& a, bool near_target, Vec3 target) {
    put<uint8_t>(a.state, agent, 1);
    if (auto* clip = value<Object*>(a.action_clip, agent)) {
        if (near_target) {
            if (const auto& list = array(s.target_actions, spawner); list.num > 0) {
                const auto action = apt::property(spawner, "TargetActions").element(int(core_natives_crt_rand()) % list.num);
                crowd_play(w, clip, action.field("AnimName").as<Name>(PropKind::Name));
                if (action.field("bFireEffects").as<bool>(PropKind::Bool)) crowd_effect(w, agent, target);
            }
            const Vec3 at = value<Vec3>(a.at, agent);
            Rot3 turn = me_vector_rotation({target.x - at.x, target.y - at.y, target.z - at.z});
            turn.pitch = 0;
            put(a.turn, agent, turn);
            put_on(w, a.turning, agent, true);
        } else {
            if (const auto& list = array(s.actions, spawner); list.num > 0)
                crowd_play(w, clip, static_cast<const Name*>(list.data)[int(core_natives_crt_rand()) % list.num]);
            put_on(w, a.turning, agent, false);
        }
    }
    if (auto* blend = value<Object*>(a.action_blend, agent)) crowd_blend(w, blend, 1.f, value<float>(s.blend_time, spawner));
    put(a.action_end, agent, float(X(crowd_time(w)) + crowd_draw(w, spawner, "ActionDuration")));
}

// USeqAct_CrowdSpawner::UpdateAgent (0x00fbefd0)
// `ticks` is 1 but for somebody unseen.
void step(World& w, Object* spawner, Object* agent, float dt, int ticks) {
    const auto& s = rows().spawner(spawner);
    const auto& a = rows().agent(agent);
    auto& me = crowd_member(w, agent, a);
    dt = std::min(dt, .033f);
    const Vec3 at = value<Vec3>(a.at, agent);
    float push_x = 0.f, push_y = 0.f;

    const int searches = value<int32_t>(a.searches, agent) + 1;
    put(a.searches, agent, searches);
    static std::vector<Object*> others;
    others.clear();
    if (searches >= value<int32_t>(s.aware_every, spawner)) {
        put(a.searches, agent, 0);
        const float radius = value<float>(s.aware, spawner);
        if (crowd_slow) slow_near(w, agent, at, radius, others);
        else crowd_near(w, agent, at, radius, others);
        if (crowd_check.on) {
            std::vector<Object*> again;
            slow_near(w, agent, at, radius, again);
            ++crowd_check.asked;
            crowd_check.different += again != others;
        }
        if (a.others.prop) {
            auto& list = *reinterpret_cast<ScriptArray*>(agent->props + a.others.offset);
            array_resize(list, int(others.size()), sizeof(Object*));
            for (int i = 0; i < list.num; ++i) {
                static_cast<Object**>(list.data)[i] = others[size_t(i)];
                note_reference(agent, others[size_t(i)]);
            }
        }
        if (a.way.prop) {
            auto* nodes = static_cast<Class*>(value<Object*>(s.node_class, spawner));
            const float distance = value<float>(s.path_distance, spawner);
            auto* way = me_crowd_path(w, at, distance, nodes, crowd_slow ? nullptr : &me.links);
            if (crowd_check.on) ++crowd_check.asked, crowd_check.different += way != me_crowd_path(w, at, distance, nodes);
            a.way.set_link(w, agent, way);
        }
    } else {
        const auto& list = array(a.others, agent);
        for (int i = 0; i < list.num; ++i) others.push_back(static_cast<Object**>(list.data)[i]);
    }

    // What draws him. Only the strongest ones count.
    static std::vector<Vec3> places;
    places.clear();
    Vec3 target{};
    float strongest = -3.4e38f, nearest = 3.4e38f;
    bool near_target = false;
    const auto& attractors = array(s.attractors, spawner);
    for (int i = 0; i < attractors.num; ++i) {
        auto* o = static_cast<Object**>(attractors.data)[i];
        if (!o || !w.is_live(o)) continue;
        const auto& row = rows().attractor(o);
        if (!on(row.on, o)) continue;
        const Vec3 there = value<Vec3>(row.at, o);
        const X x = there.x - at.x, y = there.y - at.y, z = there.z - at.z;
        const float distance = float(std::sqrt((x * x + y * y) + z * z));
        auto* cylinder = value<Object*>(row.cylinder, o);
        const float radius = cylinder ? value<float>(rows().cylinder(cylinder).radius, cylinder) : 0.f;
        if (on(row.kills, o) && value<float>(row.kill_distance, o) > distance) put(a.life, agent, .01f);
        if (radius >= distance) {
            float pull = value<float>(row.attraction, o);
            if (on(row.falloff, o)) pull = (1.f - distance / radius) * pull;
            pull = std::fabs(pull);
            if (X(pull) > X(strongest) + .0001) {
                places.assign(1, there);
                strongest = pull;
            } else if (std::fabs(X(strongest) - pull) < .0001) {
                places.push_back(there);
            }
        }
        if (on(row.acts, o) && radius / value<float>(row.action_scale, o) > distance && nearest > distance) {
            auto* thing = value<Object*>(row.target, o);
            target = thing ? w.get_vec(thing, "Location") : there;
            nearest = distance;
            near_target = true;
        }
    }

    // The others: away from the near ones, at the speed of all.
    Vec3 v = value<Vec3>(a.velocity, agent);
    float all_x = 0.f, all_y = 0.f;
    int count = 0;
    const float room = value<float>(s.avoid_radius, spawner), avoid = value<float>(s.avoid, spawner);
    for (auto* other : others) {
        if (!other || !w.is_live(other)) continue;
        const auto& row = rows().agent(other);
        const Vec3 speed = value<Vec3>(row.velocity, other), there = value<Vec3>(row.at, other);
        const Vec3 d{there.x - at.x, there.y - at.y, there.z - at.z};
        all_x += speed.x;
        all_y += speed.y;
        const float distance = std::sqrt(square(d)), gap = room - distance;
        if (gap > 0.f) {
            const float inverse = 1.f / distance, share = gap / room;
            push_x += (-(inverse * d.x) * share) * avoid;
            push_y += (-(inverse * d.y) * share) * avoid;
        }
        ++count;
    }
    if (count) {
        const float inverse = 1.f / float(count);
        all_x *= inverse;
        all_y *= inverse;
    }
    const float match = value<float>(s.match, spawner);
    float pull_x = (all_x - v.x) * match, pull_y = (all_y - v.y) * match;

    Vec3 ahead{};
    if (!places.empty()) {
        Vec3 goal = value<Vec3>(a.goal, agent);
        if (!has(places, goal)) put(a.goal, agent, goal = places[size_t(int(core_natives_crt_rand()) % int(places.size()))]);
        const Vec3 d{goal.x - at.x, goal.y - at.y, goal.z - at.z};
        ahead = me_normal(d, square(d));
        const float strength = value<float>(s.to_attractor, spawner);
        pull_x += ahead.x * strength;
        pull_y += ahead.y * strength;
    }

    auto* way = value<Object*>(a.way, agent);
    Vec3 start, end, along{};
    if (!way || !me_crowd_path_ends(w, way, start, end) || crowd_off_path(at, start, end, value<float>(s.path_distance, spawner), along)) {
        const float strength = value<float>(s.to_path, spawner);
        push_x += along.x * strength;
        push_y += along.y * strength;
    } else {
        const float strength = value<float>(s.along_path, spawner);
        if ((along.x * ahead.x + along.z * ahead.z) + along.y * ahead.y > 0.f) {
            pull_x += along.x * strength;
            pull_y += along.y * strength;
        } else {
            pull_x -= along.x * strength;
            pull_y -= along.y * strength;
        }
    }
    const float speed = std::sqrt(square(v)), damping = value<float>(a.damping, agent);
    const float free_x = push_x, free_y = push_y;
    push_x -= (speed * v.x) * damping;
    push_y -= (speed * v.y) * damping;

    // What he does on his way: a clip on the spot, now and then or at a place made for it.
    const auto next_action = [&](const char* pause) {
        const float seconds = crowd_draw(w, spawner, pause);
        put(a.action_next, agent, float(X(crowd_time(w)) + seconds));
    };
    const auto walk_again = [&] {
        put<uint8_t>(a.state, agent, 0);
        if (auto* clip = value<Object*>(a.action_clip, agent)) crowd_free_root(clip, value<Object*>(a.mesh, agent));
    };
    if (near_target && !on(a.near_before, agent) && array(s.target_actions, spawner).num > 0) next_action("TargetActionInterval");
    const float now = crowd_time(w);
    if (value<uint8_t>(a.state, agent) == 1) {
        if (now > value<float>(a.action_end, agent)) {
            if (auto* blend = value<Object*>(a.action_blend, agent)) crowd_blend(w, blend, 0.f, value<float>(s.blend_time, spawner));
            walk_again();
            if (near_target) {
                if (array(s.target_actions, spawner).num > 0) next_action("TargetActionInterval");
            } else if (array(s.actions, spawner).num > 0) {
                next_action("ActionInterval");
            }
        }
    } else if (X(now) - value<float>(a.action_end, agent) > value<float>(s.action_delay, spawner) && now > value<float>(a.action_next, agent)) {
        start_action(w, spawner, s, agent, a, near_target, target);
    } else {
        walk_again();
    }

    if (auto* blend = value<Object*>(a.speed_blend, agent)) {
        const float first = value<float>(s.speed_start, spawner);
        const float share = (speed - first) / (value<float>(s.speed_end, spawner) - first);
        crowd_blend(w, blend, share >= 0.f ? std::min(share, 1.f) : 0.f, 0.f);
    }

    if (value<uint8_t>(a.state, agent) == 1) {
        w.set_vec(agent, "Velocity", {});
        if (on(a.turning, agent)) {
            Rot3 turn = value<Rot3>(a.rotation, agent);
            const int32_t left = short_way(value<Rot3>(a.turn, agent).yaw - turn.yaw);
            float share = value<float>(s.turn_speed, spawner);
            if (ticks > 1) share = 1.f - detmath::pow(std::max(1.f - share, 0.f), float(ticks));
            turn.yaw += int32_t(std::nearbyint(float(left) * share));
            crowd_turn(w, agent, turn);
        }
    } else {
        v = {(push_x + pull_x) * dt + v.x, (push_y + pull_y) * dt + v.y, dt * 0.f + v.z};
        Vec3 to{dt * v.x + at.x, v.y * dt + at.y, at.z + v.z * dt};
        // The other ticks of somebody unseen: what pushes him stays, his own speed brakes him each time.
        for (int k = 1; k < ticks; ++k) {
            const float brake = std::sqrt(square(v)) * damping;
            v.x += (free_x - brake * v.x + pull_x) * dt;
            v.y += (free_y - brake * v.y + pull_y) * dt;
            to = {to.x + v.x * dt, to.y + v.y * dt, to.z + v.z * dt};
        }
        w.set_vec(agent, "Velocity", v);
        const int traces = value<int32_t>(a.traces, agent) + 1;
        put(a.traces, agent, traces);
        const bool world = on(s.to_world, spawner);
        if (world || on(s.to_bsp, spawner)) {
            if (const int every = value<int32_t>(s.trace_every, spawner); traces >= every) {
                put(a.traces, agent, 0);
                const float reach = value<float>(s.trace, spawner);
                const Vec3 from{reach * 0.f + to.x, reach * 0.f + to.y, reach + to.z}, down{to.x - reach * 0.f, to.y - reach * 0.f, to.z - reach};
                float time = 1.f, height = down.z;  // no ground: down to the end of the line
                const auto ground = crowd_ground(w, agent, from, down, (world ? 0x2086u : 4u) | 8u, time, height);
                if (ground == Ground::Kill) return put(a.life, agent, .01f);
                if (ground == Ground::Die) return crowd_die(w, agent);
                if (ground == Ground::Hit && .0001 > X(time)) {
                    put(a.life, agent, .01f);
                    height = to.z;
                }
                put_on(w, a.height_known, agent, true);
                put(a.rise, agent, (height - to.z) / float(every));
            }
            to.z = value<float>(a.rise, agent) + to.z;
        }
        Rot3 turn = me_vector_rotation(v);
        const int32_t yaw = value<Rot3>(a.rotation, agent).yaw;
        const int32_t most = int32_t(std::nearbyint(value<float>(s.yaw_rate, spawner) * dt * float(ticks)));
        turn.yaw = yaw + std::min(std::max(short_way(turn.yaw - yaw), -most), most);
        crowd_move(w, agent, {to.x - at.x, to.y - at.y, to.z - at.z}, turn);
    }
    put_on(w, a.near_before, agent, near_target);
}
}  // namespace

Vec3 crowd_point(Vec3 at, Vec3 start, Vec3 end) {
    const Vec3 d{end.x - start.x, end.y - start.y, end.z - start.z};
    const float share = (-1.f / ((d.z * d.z + d.y * d.y) + d.x * d.x)) *
                        (((start.z - at.z) * d.z + (start.x - at.x) * d.x) + d.y * (start.y - at.y));
    const float t = share >= 0.f ? std::min(share, 1.f) : 0.f;
    return {start.x + d.x * t, start.y + d.y * t, start.z + d.z * t};
}

bool crowd_off_path(Vec3 at, Vec3 start, Vec3 end, float distance, Vec3& way) {
    const Vec3 p = crowd_point(at, start, end);
    const X x = X(p.x) - at.x, y = X(p.y) - at.y, z = X(p.z) - at.z;
    if (std::sqrt((z * z + y * y) + x * x) - distance > 0) {
        way = {float(x), float(y), float(z)};
        if (const float length = square(way); length > 1e-8f) way = me_normal(way, length);
        return true;
    }
    const Vec3 d{start.x - end.x, start.y - end.y, start.z - end.z};
    way = me_normal(d, (d.z * d.z + d.y * d.y) + d.x * d.x);
    return false;
}

void me_tick_crowd_agent(World& w, Object* agent, float dt) {
    const auto& a = rows().agent(agent);
    // TickAuthoritative (0x00b5641e) skips performPhysics for None and for a simulated proxy.
    if (value<uint8_t>(a.physics, agent) == 0 || value<uint8_t>(a.role, agent) == 2) return;
    auto* spawner = value<Object*>(a.spawner, agent);
    if (!spawner || !w.is_live(spawner)) return w.destroy(agent), void();
    crowd_clock(w);
    int ticks = 1;
    auto& all = rows();
    // Nothing of this is kept beside the world: which tick is his comes from its frame and from the number in his name, and
    // the ticks he waited are his own count of ticks without a search, which is 0 after every step.
    const int waited = value<int32_t>(a.searches, agent);
    if (crowd_unseen(w, spawner, a, agent) && (uint32_t(w.frame()) + crowd_number(agent)) % kUnseenTicks != 0 &&
        waited < kUnseenTicks - 1) {
        put(a.searches, agent, waited + 1);
        all.members[agent].seen = all.now;  // he stands where he was, and so does his box
        return;
    }
    // The ticks he waited for, unless a picture has him: then he goes on from where he stands.
    if (value<float>(a.seen, agent) <= all.now - 1.f && value<int32_t>(rows().spawner(spawner).aware_every, spawner) <= 1)
        ticks += waited;
    step(w, spawner, agent, dt, ticks);
    // His components tick after him (0x00b54910). A tree that nobody has seen for a second waits.
    auto* mesh = value<Object*>(a.mesh, agent);
    if (mesh && w.is_live(agent) && value<float>(a.seen, agent) > crowd_time(w) - 1.f)
        if (auto* tree = animtree_runtime(w, mesh)) tree->tick(dt);
}

void me_crowd_people(World& w, std::vector<CrowdPerson>& out) {
    out.clear();
    auto* kismet = w.kismet();
    if (!kismet) return;
    for (auto* spawner : kismet->crowds()) {
        const auto& list = array(rows().spawner(spawner).members, spawner);
        for (int i = 0; i < list.num; ++i) {
            auto* agent = static_cast<Object* const*>(list.data)[i];
            if (!agent || !w.is_live(agent)) continue;
            const auto& a = rows().agent(agent);
            auto* component = value<Object*>(a.mesh, agent);
            if (!component || on(a.hidden, agent) || !w.actor_render_visible(agent)) continue;
            const auto& m = rows().mesh(component);
            auto* mesh = value<Object*>(m.mesh, component);
            if (!mesh || on(m.hidden, component)) continue;
            const auto& materials = array(m.materials, component);
            out.push_back({agent, component, mesh, materials.num ? *static_cast<Object* const*>(materials.data) : nullptr,
                           value<Vec3>(a.at, agent)});
        }
    }
}

void me_crowd_seen(World& w, Object* agent) { put(rows().agent(agent).seen, agent, crowd_time(w)); }
}  // namespace amr
