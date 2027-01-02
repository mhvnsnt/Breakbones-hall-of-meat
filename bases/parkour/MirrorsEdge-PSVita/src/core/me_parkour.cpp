#include "me_parkour.h"
#include "detmath.h"
#include "host_checks.h"
#include "perf.h"
#include "me_sp01.h"
#include "particle_look.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

#include "me_fade.h"
#include "me_hud_sparks.h"
#include "me_navigation.h"
#include "me_path_fields.h"
#include "actor_collision.h"
#include "animtree.h"
#include "audio_runtime.h"
#include "me_bot_motion.h"
#include "me_trace.h"
#include "me_training.h"
#include "me_zipline.h"
#include "me_world.h"
#include "movement.h"
#include "me_path_fields.h"
#include "natives_engine.h"
#include "particle_life.h"
#include "particle_source.h"
#include "props.h"
#include "ue_math.h"
#include "zone_ambience.h"

namespace amr {
bool ledge_order_slow = std::getenv("ME_LEDGE_ORDER_SLOW") != nullptr;
static void advance_traversal(World& w, Object* pawn, Object* move, uint8_t state, float dt);

// GOG 0x012a9740. The search goes up from the hint and then down from it, each way as long as the samples come nearer.
// Without a hint (-1) it looks at every sample. The last sample is not a candidate: the choice of the side reaches it.
float me_closest_spline_point(const Vec3* points, int count, Vec3 pos, Vec3& closest, int hint) {
    if (!points || count < 1) {
        closest = {};
        return -1;
    }
    if (count < 2) {
        closest = points[0];
        return 0;
    }
    const auto squared = [](float x, float y, float z) { return z*z + y*y + x*x; };
    const auto distance2 = [&](int i) { return squared(points[i].x - pos.x, points[i].y - pos.y, points[i].z - pos.z); };
    const int segments = count - 1;
    int nearest = 0;
    float best = std::numeric_limits<float>::max();
    const auto nearer = [&](int i) {
        const float d = distance2(i);
        if (!(d < best)) return false;
        best = d;
        nearest = i;
        return true;
    };
    if (hint < 0) {
        for (int i = 0; i < segments; ++i) nearer(i);
    } else {
        for (int i = hint; i < segments && nearer(i); ++i) {}
        for (int i = std::min(hint, count) - 1; i >= 0 && nearer(i); --i) {}
    }
    if (!nearest) nearest = 1;
    if (nearest != segments && distance2(nearest + 1) < distance2(nearest - 1)) ++nearest;
    const auto a = points[nearest-1], b = points[nearest];
    const float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z, length2 = squared(x, y, z);
    const float t = ((pos.z - a.z)*z + (pos.y - a.y)*y + (pos.x - a.x)*x) / length2;
    const Vec3 step{x * t, y * t, z * t};
    // The point can lie past the ends of the curve, or behind the segment. The parameter cannot.
    closest = {a.x + step.x, a.y + step.y, a.z + step.z};
    const double moved2 = double(step.z)*step.z + double(step.y)*step.y + double(step.x)*step.x;
    const float param = float(std::sqrt(moved2 / length2));
    return float(nearest - 1) + (param >= 0.f ? std::min(param, 1.f) : 0.f);
}

// GOG 0x00c13b00: a box that does not move against the world and the movers, never the pawns.
bool me_box_meets_world(World& w, Object* pawn, Vec3 center, Vec3 ext) {
    SweepHit hit{};
    if (collision_world() && collision_world()->point_check(center, ext, &hit, true))
        return true;
    ActorLineTrace policy{pawn, ActorTraceTargets::Blocking};
    policy.flags = 0x222c6;
    policy.skip_pawns = true;
    return actor_trace(w, pawn, center, center, ext, true, &hit, &policy);
}

namespace {
constexpr uint8_t PHYS_Flying = 4;
constexpr uint8_t PHYS_WallRunning = 12;
constexpr uint8_t PHYS_WallClimbing = 13;

// GOG 41238 DefaultInput.ini, gameplay clauses of GBA_* only. Keep the
// face-button aliases used by MeHud; move ReactionTime to the logical R2.
constexpr struct Binding {
    MeButton button;
    const char* press;
    const char* release;
} bindings[] = {
    {MeL1, "Jump", "StopJump"},
    {MeL2, "Crouch", "StopCrouch"},
    {MeR1, "LookBehind", nullptr},
    {MeR2, "AttemptReactionTime", nullptr},
    {MeCross, "UsePress", "UseRelease"},
    {MeSquare, "AttackPress", "AttackRelease"},
    // DefaultInput.ini also names ReleasedSwitchWeapon, but v536 exports
    // only the press. Dispatching the stale release aborts the next tick.
    {MeTriangle, "PressedSwitchWeapon", nullptr},
    {MeCircle, "LookAtPress", "LookAtRelease"},
    {MeStart, nullptr, "PauseGame"},
    // GBA_ZoomWeapon has a press only. The right stick has no click here (owner's choice, 24 Dec 2026).
    {MeUp, "ZoomWeapon", nullptr},
};

// TestHit builds TraceHitInfo from the target's third-person mesh. A
// skeletal body can have a different material from its neighbours.
void bone_material(Vm& vm, Frame& f, Object* mesh, uint8_t* result) {
    const auto bone = vm.get_name(f);
    vm.finish(f);
    auto& w = *vm.world;
    Object* material = w.get_object(mesh, "PhysMaterialOverride");
    auto* asset = w.get_object(mesh, "PhysicsAsset");
    auto* p = asset ? w.prop_of(asset, "BodySetup") : nullptr;
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (!material && asset && asset->props && inner && inner->pk == PropKind::Object &&
        prop_element_stride(inner) == sizeof(Object*)) {
        ScriptArray bodies;
        std::memcpy(&bodies, asset->props + p->offset, sizeof bodies);
        for (int i = 0; bodies.data && i < bodies.num; ++i) {
            auto* body = static_cast<Object**>(bodies.data)[i];
            if (body && w.get_name(body, "BoneName") == bone) {
                material = w.get_object(body, "PhysMaterial");
                break;
            }
        }
    }
    if (result) put_object(result, material);
}

// TdMove_Barge::FindAdditionalTargets (PC 0x011fa370). CalcBargeDamage
// already accepted the centre ray. Only then does the wider sweep append
// other interactable actors, leaving damage and its timing to the move.
void barge_targets(Vm& vm, Frame& f, Object* move, uint8_t*) {
    Vec3 start{}, end{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    auto* ignore = vm.get_object(f);
    Property* list = nullptr;
    auto* out = vm.get_ref(f, nullptr, &list);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* inner = list && list->pk == PropKind::Array ? prop_inner(list) : nullptr;
    auto* info = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    auto* actor = info ? info->find_prop(names().make("BargeActor")) : nullptr;
    auto* normal = info ? info->find_prop(names().make("HitNormal")) : nullptr;
    auto* location = info ? info->find_prop(names().make("HitLocation")) : nullptr;
    if (!pawn || !collision_world() || !out || !actor || actor->pk != PropKind::Object ||
        !normal || normal->pk != PropKind::Struct || normal->size() != sizeof(Vec3) ||
        !location || location->pk != PropKind::Struct || location->size() != sizeof(Vec3))
        vm.fail(&f, "invalid FindAdditionalTargets context or BargeHitInfo");

    constexpr Vec3 extent{20.f, 20.f, 20.f};
    ActorLineTrace policy{pawn, ActorTraceTargets::All};
    policy.flags = 0x209f;
    auto hits = actor_trace_hits(w, pawn, start, end, extent, false, &policy);
    auto query = policy.geometry_query(&hits);
    const auto filter = blocking_volume_trace_filter(pawn, policy.flags);
    query.filter = &filter;
    SweepHit nearest;
    collision_world()->line_trace(start, end, extent, &nearest, nullptr, -2.f, false,
                                  SweepContact::Any, &query);
    std::stable_sort(hits.begin(), hits.end(),
                     [](const auto& a, const auto& b) { return a.time < b.time; });
    const int stride = prop_element_stride(inner);
    ScriptArray targets;
    std::memcpy(&targets, out, sizeof targets);
    for (const auto& hit : hits) {
        if (!hit.actor || hit.actor == ignore || !w.get_bool(hit.actor, "bInteractable")) continue;
        const int index = targets.num;
        array_resize(targets, index + 1, stride);
        if (targets.num != index + 1) vm.fail(&f, "BargeHitInfo allocation failed");
        std::memcpy(out, &targets, sizeof targets);
        auto* row = static_cast<uint8_t*>(targets.data) + size_t(index) * stride;
        const auto direction = me_safe_normal(hit.normal, true);
        std::memcpy(row + actor->offset, &hit.actor, sizeof hit.actor);
        std::memcpy(row + normal->offset, &direction, sizeof direction);
        std::memcpy(row + location->offset, &hit.location, sizeof hit.location);
    }
}

void is_ok_to_jump(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // 0x011ac0f0 calls 0x011f3620, which returns zero. In StartMove
    // this gates NotifyJump, not CanDoMove or the launch impulse.
    const uint32_t value = 0;
    if (result) std::memcpy(result, &value, sizeof value);
}

void activate_charged(Vm& vm, Frame& f, Object* effect, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    // TdHudEffect_ReactionTime 0x012613c0 copies the charged PP envelope.
    auto* settings = w.prop_of(effect, "PPStrengthCharged");
    auto* type = settings && settings->pk == PropKind::Struct ? prop_struct_type(settings) : nullptr;
    auto duration = [&](const char* name) {
        auto* p = type ? type->find_prop(names().make(name)) : nullptr;
        if (!p || p->pk != PropKind::Float) vm.fail(&f, "invalid charged PP settings");
        float value;
        std::memcpy(&value, effect->props + settings->offset + p->offset, sizeof value);
        return value;
    };
    w.set_float(effect, "PPFadeInTimerCharged", duration("FadeInDuration"));
    w.set_float(effect, "PPPeakDurationTimerCharged", duration("Duration"));
    w.set_float(effect, "PPFadeOutTimerCharged", duration("FadeOutDuration"));
    w.set_float(effect, "PPTargetStrengthCharged", 1.f);
    w.set_float(effect, "PPCurrentStrengthCharged", 0.f);
    if (auto* pp = w.get_object(effect, "Effect")) w.set_bool(pp, "bShowInGame", false);  // his tick shows it
    w.set_bool(effect, "bIsActive", true);
}

Object* component(World& w, Object* owner, const char* key) {
    auto* p = w.prop_of(owner, key);
    Object* object = nullptr;
    if (p && p->pk == PropKind::Component && owner->props)
        std::memcpy(&object, owner->props + p->offset, sizeof object);
    return object;
}

void offset_mesh_xy(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    Vec3 offset{};
    vm.get_struct(f, &offset, sizeof offset);
    const bool world_space = vm.get_bool(f);
    vm.finish(f);
    me_offset_mesh_xy(*vm.world, pawn, offset, world_space);
}
}  // namespace

void me_offset_mesh_xy(World& w, Object* pawn, Vec3 offset, bool world_space) {
    if (world_space) {
        const auto r = w.get_rot(pawn, "Rotation");
        float x[3], y[3], z[3];
        rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
        offset = {offset.x * x[0] + offset.y * x[1] + offset.z * x[2],
                  offset.x * y[0] + offset.y * y[1] + offset.z * y[2], 0};
    }
    // 0x012ba050 clamps the accumulated offset, not the input vector.
    for (const auto* key : {"Mesh1p", "Mesh3p"}) {
        auto* mesh = component(w, pawn, key);
        if (!mesh) continue;
        auto t = w.get_vec(mesh, "Translation");
        t.x = std::clamp(t.x + offset.x, -32.f, 32.f);
        t.y = std::clamp(t.y + offset.y, -32.f, 32.f);
        w.set_vec(mesh, "Translation", t);
    }
}

// The PC asks for both events for every clip. The script of the sequence clears bCauseActorCeaseRelevant when it calls
// the pawn, and the pawn passes the call on only for the clip of its move.
void me_set_custom_anim_options(World& w, Object* slot, Object* sequence, bool root_motion, bool root_rotation) {
    const auto options = [&](const char* field, uint8_t option) {
        auto* p = w.prop_of(sequence, field);
        if (p && p->pk == PropKind::Byte && p->size() == 3) std::memset(sequence->props + p->offset, option, 3);
    };
    options("RootBoneOption", root_motion ? 2 : 0);
    options("RootRotationOption", root_rotation ? 2 : 1);
    w.set_bool(sequence, "bCauseActorCeaseRelevant", true);
    w.set_bool(sequence, "bCauseActorAnimEnd", true);
    w.set_bool(slot, "bIsPlayingCustomAnim", true);
}

namespace {
void set_target_mesh_z(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const float target = vm.get_float(f);
    const bool force = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    w.set_float(pawn, "TargetMeshTranslationZ", target);
    if (!force) return;
    // 0x012b1610 -> 0x012ba240: apply the same delta to both views,
    // clamping each translation separately to target +/- 24.
    auto* first = component(w, pawn, "Mesh1p");
    auto* third = component(w, pawn, "Mesh3p");
    if (!first && !third) vm.fail(&f, "SetTargetMeshZ without a player mesh");
    const float dz = target - w.get_vec(first ? first : third, "Translation").z;
    for (auto* mesh : {first, third}) {
        if (!mesh) continue;
        auto t = w.get_vec(mesh, "Translation");
        t.z = std::clamp(t.z + dz, target - 24.f, target + 24.f);
        w.set_vec(mesh, "Translation", t);
    }
}

// 0x012b1a40 switches on the slot type, not the active move number.
constexpr struct Slot { const char* first; const char* third; } slots[] = {
    {"CustomCannedNode1p", "CustomCannedNode3p"},
    {"CustomCannedUpperBodyNode1p", "CustomCannedUpperBodyNode3p"},
    {"CustomFullBodyNode1p", "CustomFullBodyNode3p"},
    {"CustomFullBodyDirNode1p", "CustomFullBodyDirNode3p"},
    {"CustomUpperBodyNode1p", "CustomUpperBodyNode3p"},
    {"CustomLowerBodyNode1p", "CustomLowerBodyNode3p"},
    {"CustomCameraNode", nullptr},
    {"CustomWeaponNode1p", "CustomWeaponNode3p"},
    {nullptr, "CustomFaceNode"},
};

void get_custom_animation(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    const auto type = vm.get_byte(f);
    vm.finish(f);
    auto& w = *vm.world;
    Object* seq = nullptr;
    // 0x012b1760 has no answer for a clip of the lower body.
    if (type < std::size(slots) && type != 5) {
        const bool first = component(w, pawn, "Mesh") == component(w, pawn, "Mesh1p");
        const auto* key = first ? slots[type].first : slots[type].third;
        if (auto* node = key ? w.get_object(pawn, key) : nullptr)
            if (auto* rt = animtree_runtime_for_object(w, node)) seq = rt->custom_sequence(node);
    }
    if (result) std::memcpy(result, &seq, sizeof seq);
}

void set_slot_blend_out_time(Vm& vm, Frame& f, Object* node, uint8_t*) {
    const float seconds = vm.get_float(f);
    vm.finish(f);
    vm.world->set_float(node, "PendingBlendOutTime", seconds);
}

void set_custom_anims_blend_out_time(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const auto type = vm.get_byte(f);
    const float seconds = vm.get_float(f);
    vm.finish(f);
    if (type >= std::size(slots)) return;
    auto& w = *vm.world;
    const auto set = [&](size_t kind) {
        for (auto* key : {slots[kind].first, slots[kind].third})
            if (auto* node = key ? w.get_object(pawn, key) : nullptr) w.set_float(node, "PendingBlendOutTime", seconds);
    };
    set(type);
    // 0x012b2200: the face (8) goes on into the canned kind (0), and that one into the canned upper body (1).
    if (type == 8) set(0);
    if (type == 8 || type == 0) set(1);
}

void play_in_slot(Vm& vm, Frame& f, Object* pawn, uint8_t type, Name name, float rate, float in, float out, bool loop,
                  bool override_anim, bool motion, bool rotation) {
    auto& w = *vm.world;
    auto play = [&](const char* key, const char* mesh) {
        if (!key) return;
        auto* node = w.get_object(pawn, key);
        if (!node) return;
        auto* rt = animtree_runtime_for_object(w, node);
        if (!rt) vm.fail(&f, "missing animation runtime for " + node->path());
        // TdMove_Climb reuses an ascent clip in reverse for a downward
        // step. Starting at zero would immediately end the sequence.
        const float start = rate < 0.f && w.get_byte(pawn, "MovementState") == 21
                                ? w.get_float(rt->find_sequence(name), "SequenceLength") : 0.f;
        // 0x012baa50 sets root options only after successful slot playback.
        if (!rt->play_custom_anim(node, name, rate, in, out, loop, override_anim, start)) return;
        auto* seq = rt->custom_sequence(node);
        if (!seq) vm.fail(&f, "missing custom animation sequence");
        // SwingStrafe uses the same clip in reverse along the other side.
        if (rate < 0 && name == names().make("SwingStrafe") && w.get_float(seq, "CurrentTime") == 0.f)
            rt->set_position(seq, rt->playback_length(seq) * -rate, false);
        // 0x012baaa7: what the camera and the weapon slot play also moves the view.
        if ((type == 6 || type == 7) && key == slots[type].first) w.set_bool(seq, "bDeltaCameraAnimation", true);
        const bool active = component(w, pawn, "Mesh") == component(w, pawn, mesh);
        me_set_custom_anim_options(w, node, seq, motion && active, rotation);
    };
    play(slots[type].first, "Mesh1p");
    // For the clip of a weapon 0x012b1a40 asks after her first person mesh both times.
    play(slots[type].third, type == 7 ? "Mesh1p" : "Mesh3p");
}

void play_custom_anim(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const auto type = vm.get_byte(f);
    const auto name = vm.get_name(f);
    const float rate = vm.get_float(f);
    const float in = vm.get_float(f);
    const float out = vm.get_float(f);
    const bool loop = vm.get_bool(f);
    const bool override_anim = vm.get_bool(f);
    const bool motion = vm.get_bool(f);
    const bool rotation = vm.get_bool(f);
    vm.finish(f);
    if (type >= std::size(slots)) return;
    play_in_slot(vm, f, pawn, type, name, rate, in, out, loop, override_anim, motion, rotation);
}

// 0x012b0d60: her view jerks when she is hit. `from` is the side, a full turn is 1: ahead 0, right .25, behind .5, left .75.
void play_hit_reaction(Vm& vm, Frame& f, Object* pawn, float from, bool taser) {
    const char* clip = taser ? "gethittaser" : from <= .125f || from >= .875f ? "gethitfront"
                     : from < .375f ? "gethitright" : from < .625f ? "gethitback" : "gethitleft";
    play_in_slot(vm, f, pawn, 6, names().make(clip), 1.f, .15f, .15f, false, false, false, false);
}

void display_hit(Vm& vm, Frame& f, Object* manager, uint8_t*) {
    // Retail TdGame.TdHudEffectManager.DisplayHit(vector HitDir, int Damage, byte DamageType).
    Vec3 hit_dir{};
    vm.get_struct(f, &hit_dir, sizeof hit_dir);
    const int damage = vm.get_int(f);
    const uint8_t kind = vm.get_byte(f);
    vm.finish(f);
    if (!vm.me_state || !vm.world) return;
    auto& w = *vm.world;
    // Record the hit impulse timestamp for live HUD blood-vignette telemetry.
    vm.me_state->hit_flash_time = w.time();
    auto* pawn = w.get_object(manager, "ThePlayerPawn");
    if (!pawn) return;
    const float side = me_hit_side(w, pawn, hit_dir);
    const auto order = me_start_hit(w, manager, damage, kind, side);
    if (order.black)
        w.event_parms(manager, "FadeOutHelper", [&](Function* fn, uint8_t* args) {
            const float seconds = .2f, black[4] = {0.f, 0.f, 0.f, 1.f};
            if (auto* p = fn->find_prop(names().make("Time"))) std::memcpy(args + p->offset, &seconds, sizeof seconds);
            if (auto* p = fn->find_prop(names().make("FadeColor"))) std::memcpy(args + p->offset, black, sizeof black);
            if (auto* p = fn->find_prop(names().make("bRealTime"))) bool_set(p, args + p->offset, true);
        });
    if (order.view) play_hit_reaction(vm, f, pawn, order.taser ? .5f : side, order.taser);
    if (order.particles) me_hit_sparks(w, manager, w.get_object(manager, order.taser ? "TaserHitEffect" : "BulletHitEffect"), order.taser ? .5f : side);
}

float relative_extent(float base, float x, float y);
using me_trace::movement_hit;

// PC scalar helpers shared by UTdMove and TdPhysicsMove. Preserve the
// instruction-specific sum order, ties and unordered branch directions.
using Extended = double;
constexpr float kRadians = 0.01745329238474369f;
constexpr float kDiagonal = 0.8284270167350769f;
float pc_min(float a, float b) { return b >= a ? a : b; }
float pc_max(float a, float b) { return a >= b ? a : b; }
int32_t pc_trunc(float a) { return a >= -0x1p31f && a < 0x1p31f ? int32_t(a) : INT32_MIN; }
int32_t wrap_add(int32_t a, int32_t b) { return int32_t(uint32_t(a) + uint32_t(b)); }
int32_t wrap_sub(int32_t a, int32_t b) { return int32_t(uint32_t(a) - uint32_t(b)); }
Vec3 plus(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
Vec3 minus(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec3 times(Vec3 a, float s) { return {a.x*s, a.y*s, a.z*s}; }
float dot3(Vec3 a, Vec3 b) {
    return a.x*b.x + a.y*b.y + a.z*b.z;
}

float dot_zyx(Vec3 a, Vec3 b) { return (a.z*b.z + a.y*b.y) + a.x*b.x; }
Extended wide_dot(Vec3 a, Vec3 b) {
    return (Extended(a.x)*b.x + Extended(a.y)*b.y) + Extended(a.z)*b.z;
}
Extended distance_xy(Vec3 a, Vec3 b) {
    const Extended y = Extended(a.y)-b.y, x = Extended(a.x)-b.x;
    return std::sqrt(y*y + x*x);
}
Vec3 axis(Rot3 r, int i = 0) {
    float m[3][3];
    rot_axes(r.pitch & 65535, r.yaw & 65535, r.roll & 65535, m[0], m[1], m[2]);
    return {m[i][0], m[i][1], m[i][2]};
}

Vec3 pc_normal(Vec3 v, float q) {
    if (q == 1.f) return v;
    if (1.e-8f > q) return {};
    return times(v, detmath::refined_inverse_sqrt(q));
}

Vec3 pc_safe_normal(Vec3 v, bool zyx_order) {
    return pc_normal(v, zyx_order ? dot_zyx(v, v) : (v.x*v.x + v.y*v.y) + v.z*v.z);
}

Vec3 pc_flat_normal(Vec3 v) {
    const float q = v.y*v.y + v.x*v.x;
    if (q == 1.f && v.z == 0.f) return v;
    if (1.e-8f > q) return {};
    const float s = detmath::refined_inverse_sqrt(q);
    return {v.x*s, v.y*s, 0.f};
}

Extended support_radius(Vec3 n, float radius, bool feet) {
    const float m = pc_max(std::fabs(n.x), std::fabs(n.y)), q = m*m;
    const float clamped = feet ? (q < 1.f ? q : 1.f) : (q >= 1.f ? 1.f : q);
    return (1 + std::sqrt(1. - clamped)*m*kDiagonal)*radius;
}

// Local UTdMove::MovementTrace helper (PC 0x011f3f40): saves and enables
// PawnOwner.bCollideWorld, leaves non-Actor/non-Time fields untouched on miss.
bool pc_local_trace(World& w, Object* pawn, SweepHit& hit, Vec3 end, Vec3 start,
                    Vec3 extent, uint32_t flags, uint64_t batch = 0) {
    const bool prev_collide_world = w.get_bool(pawn, "bCollideWorld");
    w.set_bool(pawn, "bCollideWorld", true);
    SweepHit tmp{};
    const bool found = collision_world() && 
        movement_hit(w, pawn, start, end, extent, flags | 0x400, tmp, true, true,
                     SweepContact::Any, batch, nullptr, batch != 0);
    w.set_bool(pawn, "bCollideWorld", prev_collide_world);
    if (found) {
        hit = tmp;
        return true;
    }
    hit.time = 1.f;
    hit.actor = nullptr;
    return false;
}

// The PC's 00C14910: the nearest thing that a line meets.
bool pc_ray(World& w, Object* source, SweepHit& hit, Vec3 end, Vec3 start, uint32_t flags) {
    return collision_world() && movement_hit(w, source, start, end, {}, flags | 0x400, hit, true, true, SweepContact::Any);
}

Object* cylinder_of(World& w, Object* owner) {
    if (!owner) return nullptr;
    if (auto* c = component(w, owner, "CylinderComponent")) return c;
    return w.get_object(owner, "CylinderComponent");
}

// UTdMove::TestCanUnCrouch (PC 0x011fa8d0): sweeps the TdPawn CDO cylinder
// upward from PawnOwner.Location by (H * 2 - 122) via MovementTraceForBlocking.
bool test_can_uncrouch_impl(World& w, Object* move) {
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) return false;
    const Vec3 start = w.get_vec(pawn, "Location");
    auto* td_pawn_cls = w.linker().find_class("TdGame.TdPawn");
    Object* cdo = td_pawn_cls ? td_pawn_cls->cdo : nullptr;
    auto* cyl = cylinder_of(w, cdo);
    if (!cyl) return false;
    const float h = w.get_float(cyl, "CollisionHeight");
    const float r = w.get_float(cyl, "CollisionRadius");
    const Vec3 end{start.x, start.y, (h * 2.f - 122.f) + start.z};
    return !me_movement_trace_for_blocking(w, pawn, end, start, {r, r, h});
}

void test_can_uncrouch(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) vm.fail(&f, "TestCanUnCrouch requires a pawn and level collision");
    const uint32_t ok = test_can_uncrouch_impl(w, move) ? 1u : 0u;
    if (result) std::memcpy(result, &ok, sizeof ok);
}

// UTdMove::GetLastMovementTraceInfoStatic (PC 0x011ab900 -> 0x011f2d80).
// Reads the persistent per-session last trace actor (0x01f75ce4) and actor
// exclusion flags only (no component bDeny* bits).
void get_last_movement_trace_info_static(Vm& vm, Frame& f, Object*, uint8_t*) {
    Object* tmp_actor = nullptr;
    int32_t tmp_hands = 0, tmp_feet = 0;
    auto* out_actor = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp_actor));
    auto* out_hands = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp_hands));
    auto* out_feet = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp_feet));
    vm.finish(f);
    auto& w = *vm.world;
    Object* actor = vm.me_state ? vm.me_state->last_movement_trace_actor : nullptr;
    const int32_t hands = (actor && w.get_bool(actor, "bExludeHandMoves")) ? 1 : 0;
    const int32_t feet = (actor && w.get_bool(actor, "bExludeFootMoves")) ? 1 : 0;
    std::memcpy(out_actor, &actor, sizeof actor);
    std::memcpy(out_hands, &hands, sizeof hands);
    std::memcpy(out_feet, &feet, sizeof feet);
}

// UTdMove_Slide::FloorDeclineTooSteep (PC 0x011abc10 -> 0x011f30a0).
// Exact x87 binary64 comparison ((Floor.y + Floor.x)*0.0 - Floor.z*1.0) > -0.72.
void floor_decline_too_steep(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn) vm.fail(&f, "FloorDeclineTooSteep requires PawnOwner");
    const Vec3 floor = w.get_vec(pawn, "Floor");
    volatile double xy = (double(floor.y) + double(floor.x)) * 0.0;
    const double lhs = xy - double(floor.z) * 1.0;
    const uint32_t steep = (lhs > -0.72) ? 1u : 0u;
    if (result) std::memcpy(result, &steep, sizeof steep);
}

// UTdMove_WallClimb::CheckDoubleJump (PC 0x011ac3e0 -> 0x011f5820).
void try_double_jump(World& w, Object* move) {
    if (w.get_bool(move, "bPerformedDoubleJump")) return;
    if (!w.get_bool(move, "bFoundPossibleHandPlant")) return;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn) return;
    Vec3 vel = w.get_vec(pawn, "Velocity");
    if (!(w.get_float(move, "MinUpwardsVelocityToDoubleJump") > vel.z)) return;
    const Vec3 dest = w.get_vec(move, "PossibleEdgeDestination");
    if (!(480.f > (dest.z - w.get_float(move, "GroundZLoc")))) return;
    auto* cyl = cylinder_of(w, pawn);
    const float h = cyl ? w.get_float(cyl, "CollisionHeight") : 0.f;
    const float a = ((dest.z - (h + w.get_vec(pawn, "Location").z)) + 4.f) *
                    w.get_float(move, "WallClimbingGravity") * 4.f;
    const float clamped = (a >= 0.01f) ? a : 0.01f;
    vel.z = float(std::sqrt(double(clamped)));
    w.set_vec(pawn, "Velocity", vel);
    w.set_vec(pawn, "Acceleration", pc_safe_normal(vel, /*zyx_order=*/false));
    w.set_bool(move, "bPerformedDoubleJump", true);
    w.event(move, "PerformDoubleJump");
}

void check_double_jump(Vm& vm, Frame& f, Object* move, uint8_t*) {
    vm.finish(f);
    try_double_jump(*vm.world, move);
}

// 0x011f9920 traces with the flag of the level geometry alone. The BSP needs flag 4 (0x00c111da), a mover flag 2
// (0x00b92200), a pawn flag 1 (0x00f2e070), any other actor flag 0x10 unless it is world geometry (0x00b92180).
struct FixedWorldTrace : ActorLineTrace {
    World& w;

    FixedWorldTrace(World& world, Object* pawn)
        : ActorLineTrace{pawn, ActorTraceTargets::World, false, true, false, 0x480, 1.f, true}, w(world) {}
    static bool accepts(const void* context, Object* actor, Object* component, CollisionSource source) {
        const auto& t = static_cast<const FixedWorldTrace&>(*static_cast<const ActorLineTrace*>(context));
        return source != CollisionSource::Bsp && actor && t.w.get_bool(actor, "bWorldGeometry") &&
               t.ActorLineTrace::accepts(actor, component, source);
    }
};

bool trace_fixed_world(World& w, Object* pawn, Vec3 end, Vec3 start, SweepHit& hit) {
    const FixedWorldTrace fixed{w, pawn};
    LineTraceQuery query{FixedWorldTrace::accepts, static_cast<const ActorLineTrace*>(&fixed)};
    query.simple_box = true;
    query.material = true;
    return collision_world()->line_trace(start, end, {2, 2, 2}, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
}

void trace_between_actors(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 end{}, start{};
    vm.get_struct(f, &end, sizeof end);
    vm.get_struct(f, &start, sizeof start);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) vm.fail(&f, "disarm trace needs pawn and collision");
    SweepHit hit{};
    const bool blocked = trace_fixed_world(w, pawn, end, start, hit);
    if (vm.me_state) vm.me_state->last_movement_trace_actor = blocked ? hit.actor : nullptr;
    if (result) put_bool(result, blocked);
}

void movement_trace(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    uint8_t place[sizeof(Vec3)]{}, normal[sizeof(Vec3)]{};
    auto* out_place = vm.get_ref(f, place);
    auto* out_normal = vm.get_ref(f, normal);
    Vec3 end{}, start{}, extent{};
    vm.get_struct(f, &end, sizeof end);
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &extent, sizeof extent);
    const bool closest = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) vm.fail(&f, "MovementTrace needs pawn and collision");
    SweepHit hit{};
    // 0x011f9760 uses 0x22ce + 0x200 when FindClosest is supplied and true.
    const auto flags = closest ? 0x24ce : 0x22ce;
    // 0x011f9787 calls the same local trace as FindWall: the simple body of a mesh, and the place pulled back from the contact.
    const uint32_t found = pc_local_trace(w, pawn, hit, end, start, extent, flags);
    if (vm.me_state) vm.me_state->last_movement_trace_actor = found ? hit.actor : nullptr;
    if (found) {
        std::memcpy(out_place, &hit.location, sizeof hit.location);
        std::memcpy(out_normal, &hit.normal, sizeof hit.normal);
    }
    if (result) std::memcpy(result, &found, sizeof found);
}

void is_overlapping(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    auto* other = vm.get_object(f);
    vm.finish(f);
    auto& w = *vm.world;
    const uint32_t hit = self != other && w.is_live(self) && w.is_live(other) &&
                         bodies_touch(w, actor_shape(w, self), actor_shape(w, other));
    if (result) std::memcpy(result, &hit, sizeof hit);
}

void check_valid_floor(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    Vec3 direction{}, normal{};
    vm.get_struct(f, &direction, sizeof direction);
    vm.get_struct(f, &normal, sizeof normal);
    const bool slide = vm.get_bool(f);
    vm.finish(f);
    const uint32_t valid = me_check_valid_floor(*vm.world, pawn, direction, normal, slide);
    if (result) std::memcpy(result, &valid, sizeof valid);
}

bool is_soft_landing_hit(World& w, SweepHit& hit) {
    // The trace of a move (0x011f3f40) leaves the plain material in the hit, not the instance that the mesh wears.
    // A physical material that only the instance names does not count.
    auto* phys = component_hit_physical_material(w, hit);
    hit.material_interface = material_without_instances(w, hit.material_interface);
    if (!hit.material_interface) hit.section = -1;  // named once: the instance must not come back
    if (!hit.producer_phys_material) phys = component_hit_physical_material(w, hit);
    auto* property = w.get_object(phys, "PhysicalMaterialProperty");
    return property && apt::is_a(property, "TdPhysicalMaterialProperty") &&
           w.get_bool(property, "bEnableSoftLanding");
}

void landing_surface(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* cylinder = component(w, pawn, "CylinderComponent");
    if (!cylinder || !collision_world()) vm.fail(&f, "landing needs cylinder and collision");
    // 0x011f9fc0: only a near-horizontal contact with a soft material
    // counts. Height and skill-roll eligibility belong to Landing.StartMove.
    const Vec3 pos = w.get_vec(pawn, "Location");
    Vec3 end = pos;
    end.z = end.z - w.get_float(cylinder, "CollisionHeight") - 20.f;
    SweepHit hit;
    uint32_t soft = 0;
    // T#14105 flattens the cylinder to five units but keeps its radius.
    const float r = w.get_float(cylinder, "CollisionRadius");
    if (movement_hit(w, pawn, pos, end, {r, r, 5.f}, 0x24c6, hit) && hit.normal.z > .9f &&
        is_soft_landing_hit(w, hit)) {
        w.set_bool(move, "bLastLandingWasOnSoftObject", true);
        // The instance that the script then animates: the first of the actor's mesh, else of the mesh hit. The hit holds none.
        const auto as = [&](Object* object, const char* type) { return object && object->is_a(w.linker().find_class(type)) ? object : nullptr; };
        Object* material = nullptr;
        if (auto* actor = as(hit.actor, "Engine.StaticMeshActor"))
            material = as(mesh_first_material(w, component(w, actor, "StaticMeshComponent"), hit), "Engine.MaterialInstanceConstant");
        if (auto* mesh = as(hit.component, "Engine.StaticMeshComponent"); mesh && !material)
            material = as(mesh_first_material(w, mesh, hit), "Engine.MaterialInstanceConstant");
        w.set_object(move, "SoftLandingMaterialInstance", material);
        soft = 1;
    }
    if (result) std::memcpy(result, &soft, sizeof soft);
}

void play_sound(Vm& vm, Frame& f, Object* actor, uint8_t*) {
    auto* cue = vm.get_object(f);
    vm.get_bool(f);  // replication
    vm.get_bool(f);
    const bool stop_with_owner = vm.get_bool(f);
    Vec3 position{};
    vm.get_struct(f, &position, sizeof position);
    const bool use_position = vm.last_parm_given();
    vm.get_bool(f);
    // v536 has a seventh optional parameter (bPlayOnSelf). The landing
    // script supplies two explicit empty parms after the sound location.
    vm.get_bool(f);
    vm.finish(f);
    if (auto* audio = audio_instance(vm))
        audio->actor_play_sound(actor, cue, use_position ? &position : nullptr, use_position, nullptr,
                                stop_with_owner ? SoundTie::Unknown : SoundTie::Loose);
}

bool move_actor_delta(World& w, Object* actor, Vec3 delta, const Rot3* rotation = nullptr) {
    if (!w.is_live(actor)) return false;
    // A pure yaw change leaves the pawn's vertical cylinder invariant.
    if (rotation && delta.x == 0 && delta.y == 0 && delta.z == 0) {
        w.set_rot(actor, "Rotation", *rotation);
        return true;
    }
    if (actor->is_a(w.pawn_class()) && collision_world()) return me_move_pawn(w, actor, delta);
    const auto pos = w.get_vec(actor, "Location");
    Vec3 end{pos.x + delta.x, pos.y + delta.y, pos.z + delta.z};
    auto* cylinder = cylinder_of(w, actor);
    if (cylinder && collision_world() && w.get_bool(actor, "bCollideWorld")) {
        const float radius = w.get_float(cylinder, "CollisionRadius");
        const float height = w.get_float(cylinder, "CollisionHeight");
        const auto filter = blocking_volume_trace_filter(actor);
        LineTraceQuery query{};
        query.filter = &filter;
        SweepHit hit;
        if (collision_world()->sweep_cylinder(pos, end, radius, height, &hit, &delta, &query))
            end = hit.location;
    }
    w.set_vec(actor, "Location", end);
    return end.x != pos.x || end.y != pos.y || end.z != pos.z;
}

void move_actor(Vm& vm, Frame& f, Object* actor, uint8_t* result) {
    Vec3 delta{};
    vm.get_struct(f, &delta, sizeof delta);
    vm.finish(f);
    const uint32_t moved = move_actor_delta(*vm.world, actor, delta) ? 1u : 0u;
    if (result) std::memcpy(result, &moved, sizeof moved);
}

Object* move_at(World& w, Object* pawn, uint8_t index) {
    auto* p = w.prop_of(pawn, "Moves");
    if (!p || p->pk != PropKind::Array || prop_element_stride(prop_inner(p)) != sizeof(Object*))
        return nullptr;
    ScriptArray moves;
    std::memcpy(&moves, pawn->props + p->offset, sizeof moves);
    return moves.data && index < moves.num ? static_cast<Object**>(moves.data)[index] : nullptr;
}

Object* active_move(World& w, Object* pawn) {
    return move_at(w, pawn, w.get_byte(pawn, "MovementState"));
}

// Keep the history on the live pawn, never on its CDO or in a global map.
struct SpeedSamples {
    float* times;
    float* distances;
    int32_t& cursor;
    int count;
    float window;

    SpeedSamples(World& w, Object* pawn)
        : times(nullptr), distances(nullptr), cursor(integer(w, pawn, "ASSlotPointer")),
          count(integer(w, pawn, "ASPollSlots")), window(w.get_float(pawn, "ASFilterTime")) {
        if (count <= 0 || count > 4096 || !(window > 0) || cursor < 0 || cursor >= count)
            throw std::runtime_error("invalid TdPawn speed history");
        auto values = [&](const char* key) {
            auto* p = w.prop_of(pawn, key);
            if (!p || p->pk != PropKind::Array || !prop_inner(p) || prop_inner(p)->pk != PropKind::Float)
                throw std::runtime_error("invalid TdPawn speed array");
            auto& a = *reinterpret_cast<ScriptArray*>(pawn->props + p->offset);
            if (a.num != count) array_resize(a, count, sizeof(float));
            if (!a.data || a.num != count) throw std::runtime_error("cannot allocate TdPawn speed history");
            return static_cast<float*>(a.data);
        };
        times = values("ASTimeData");
        distances = values("ASDistanceData");
    }

    static int32_t& integer(World& w, Object* pawn, const char* name) {
        auto* p = w.prop_of(pawn, name);
        if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid TdPawn integer property");
        return *reinterpret_cast<int32_t*>(pawn->props + p->offset);
    }

    float average(float duration) const {
        // 0x012ba620 sums whole slots, starting at the current cursor.
        const int slots = int(count * std::clamp(duration, 0.f, window) / window);
        float t = 0, d = 0;
        for (int i = 0, j = cursor; i < slots; ++i, j = j ? j - 1 : count - 1) {
            t += times[j];
            d += distances[j];
        }
        return t > 0 ? d / t : 0;
    }
};

void sample_speed(World& w, Object* pawn, float dt) {
    SpeedSamples samples(w, pawn);
    float interval = w.get_float(pawn, "ASPollInterval");
    if (interval <= 0) {
        interval = samples.window / samples.count;
        w.set_float(pawn, "ASPollInterval", interval);
    }
    const float t = w.get_float(pawn, "ASPollTimer") + dt;
    const auto v = w.get_vec(pawn, "Velocity");
    w.set_float(pawn, "ASPollTimer", t);
    const auto distance = distance_xy(v, {}) * (w.get_bool(pawn, "bGoingForward") ? 1 : -1) * dt;
    const float d = w.get_float(pawn, "ASDistanceAccum") + (distance >= 0 ? float(distance) : 0.f);
    w.set_float(pawn, "ASDistanceAccum", d);
    if (!(t > interval)) return;
    samples.distances[samples.cursor] = d;
    samples.times[samples.cursor] = t;
    ++samples.cursor;
    w.set_float(pawn, "ASPollTimer", 0.f);
    w.set_float(pawn, "ASDistanceAccum", 0.f);
    if (samples.cursor == samples.count) samples.cursor = 0;
    float total = 0, elapsed = 0;
    for (int i = 0; i < samples.count; ++i) {
        total += samples.distances[i];
        elapsed += samples.times[i];
    }
    w.set_float(pawn, "AverageSpeed", total / elapsed);
}

void average_speed(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    const float duration = vm.get_float(f);
    vm.finish(f);
    const float speed = SpeedSamples(*vm.world, pawn).average(duration);
    if (result) std::memcpy(result, &speed, sizeof speed);
}

int signed_yaw(int yaw) {
    const int wrapped = yaw & 65535;
    return wrapped >= 32768 ? wrapped - 65536 : wrapped;
}

bool is_hanging_free(World& w, Object* grab);

void get_aim_mode(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    const bool check_view = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    // UTdMove (0x011f2d70) returns the configured AimMode. UTdMove_Climb (0x011f30e0) and
    // UTdMove_Grab (0x011f2dd0) free one arm when she looks over that shoulder. A grip
    // without a wall for the feet keeps both hands. UTdMove_Jump (0x011f3640) always answers both arms.
    auto mode = apt::is_a(move, "TdMove_Jump") ? uint8_t(2) : w.get_byte(move, "AimMode");
    const bool grab = apt::is_a(move, "TdMove_Grab");
    if (check_view && (grab ? !is_hanging_free(w, move) : apt::is_a(move, "TdMove_Climb"))) {
        auto* pawn = w.get_object(move, "PawnOwner");
        if (auto* controller = w.get_object(pawn, "Controller")) {
            const int yaw = signed_yaw(wrap_sub(w.get_rot(controller, "Rotation").yaw, w.get_rot(pawn, "Rotation").yaw));
            // A float in the class of the ledge, a whole number in the one of the ladder.
            const float turn = grab ? w.get_float(move, "StartTurningAngle")
                                    : float(apt::property(move, "StartTurningAngle").as<int32_t>(PropKind::Int));
            if (float(yaw) > turn) mode = 1;
            else if (-0.f - turn > float(yaw)) mode = 0;
        }
    }
    if (result) *result = mode;
}

}  // namespace

void me_place_body(World& w, Object* pawn, Object* mesh) {
    auto* place = w.prop_of(mesh, "LocalToWorld");
    float m[4][4];
    if (!place || place->size() != sizeof m) return;
    const auto own = w.get_rot(mesh, "Rotation"), turned = w.get_rot(pawn, "Rotation");
    float a[3][3], b[3][3];
    collision_rot_axes(own.pitch, own.yaw, own.roll, a[0], a[1], a[2]);
    collision_rot_axes(turned.pitch, turned.yaw, turned.roll, b[0], b[1], b[2]);
    const auto offset = w.get_vec(mesh, "Translation"), at = w.get_vec(pawn, "Location");
    for (int k = 0; k < 3; ++k) {
        for (int i = 0; i < 3; ++i) m[i][k] = a[i][0]*b[0][k] + a[i][1]*b[1][k] + a[i][2]*b[2][k];
        m[3][k] = offset.x*b[0][k] + offset.y*b[1][k] + offset.z*b[2][k] + (k == 0 ? at.x : k == 1 ? at.y : at.z);
        m[k][3] = 0.f;
    }
    m[3][3] = 1.f;
    std::memcpy(mesh->props + place->offset, m, sizeof m);
}

void me_place_flash(World& w, Object* gun) {
    auto* flash = w.get_object(gun, "MuzzleFlashPSC");
    // Mirror's Edge has no AttachedToSkelComponent, so the mesh comes from the gun: a shooter without a body holds the
    // third person one.
    auto* mesh = w.get_object(gun, "Mesh3p");
    auto* place = flash ? w.prop_of(flash, "LocalToWorld") : nullptr;
    float m[4][4]{};
    if (!mesh || !place || place->size() != sizeof m) return;
    // Both callers restrict this to a dummy's unanimated gun. Only the component-to-world frame changes.
    auto* asset = w.get_object(mesh, "SkeletalMesh");
    const auto socket = w.get_name(gun, "MuzzleFlashSocket");
    auto found = w.dummy_muzzles_.find(mesh);
    if (found == w.dummy_muzzles_.end() || found->second.asset != asset || !(found->second.socket == socket)) {
        World::DummyMuzzle pose{asset, socket, {}, {}, {}, {}};
        auto* tree = animtree_runtime(w, mesh);
        if (!tree || !tree->socket_transform(socket, 1, &pose.at, &pose.turn)) return;
        animtree_mesh_import(w.linker(), asset, &pose.origin, &pose.import);
        found = w.dummy_muzzles_.insert_or_assign(mesh, pose).first;
    }
    const auto& pose = found->second;
    const auto& at = pose.at;
    const auto& turn = pose.turn;
    Mat4 body;
    if (!animtree_mesh_matrix(w, mesh, pose.origin, pose.import, body)) return;
    float own[4][3];
    collision_rot_axes(turn.pitch, turn.yaw, turn.roll, own[0], own[1], own[2]);
    own[3][0] = at.x; own[3][1] = at.y; own[3][2] = at.z;
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 3; ++k)
            m[i][k] = own[i][0]*body.m[k] + own[i][1]*body.m[4+k] + own[i][2]*body.m[8+k] + (i == 3 ? body.m[12+k] : 0.f);
    m[3][3] = 1.f;
    std::memcpy(flash->props + place->offset, m, sizeof m);
}

void me_body_place(World& w, Object* pawn, Object* mesh, float (&out)[4][4]) {
    auto* place = w.prop_of(mesh, "LocalToWorld");
    if (!place || place->size() != sizeof out) throw VmError{"missing LocalToWorld of a body"};
    std::memcpy(out, mesh->props + place->offset, sizeof out);
    if (out[3][3] == 1.f) return;
    me_place_body(w, pawn, mesh);  // it has not ticked yet
    std::memcpy(out, mesh->props + place->offset, sizeof out);
}

namespace {

void update_leg_matrix(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const int yaw = vm.get_int(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto* mesh = component(w, pawn, "Mesh");
    auto* legs = w.prop_of(mesh, "LocalToLegRotatedWorld");
    float body[4][4], matrix[4][4];
    if (!mesh || !legs || legs->size() != sizeof matrix) vm.fail(&f, "missing PC leg matrix");
    // 0x012ba830 turns LocalToWorld by the yaw that the legs have beyond the actor's. LocalToWorld is the place of the last
    // tick of the body: when the actor has turned since, the legs lag behind by that turn.
    me_body_place(w, pawn, mesh, body);
    const int beyond = signed_yaw(wrap_sub(yaw, w.get_rot(pawn, "Rotation").yaw));
    const float c = UeMath::get().cos_u(beyond), s = UeMath::get().sin_u(beyond);
    std::memcpy(matrix, body, sizeof matrix);
    for (int k = 0; k < 3; ++k) {
        matrix[0][k] = c*body[0][k] + s*body[1][k];
        matrix[1][k] = c*body[1][k] - s*body[0][k];
    }
    std::memcpy(mesh->props + legs->offset, matrix, sizeof matrix);
}

bool set_move(World& w, Object* pawn, uint8_t index, bool check = false) {
    return w.event_parms(pawn, "SetMove", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("NewMove"));
        if (!p || p->pk != PropKind::Byte) throw std::runtime_error("unexpected TdPawn.SetMove ABI");
        args[p->offset] = index;
        if (check) {
            auto* flag = fn->find_prop(names().make("bCheckCanDo"));
            if (flag) bool_set(flag, args + flag->offset, true);
        }
    }) && w.get_byte(pawn, "MovementState") == index;
}

struct Spline {
    const Vec3* points;
    int count;

    Spline(World& w, Object* volume) {
        auto* p = w.prop_of(volume, "SplineLocations");
        auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
        if (!inner || inner->pk != PropKind::Struct || prop_element_stride(inner) != sizeof(Vec3))
            throw VmError{"unexpected movement spline layout"};
        ScriptArray a;
        std::memcpy(&a, volume->props + p->offset, sizeof a);
        points = static_cast<const Vec3*>(a.data);
        count = a.num;
        if (count < 2 || !points) throw VmError{"missing movement spline samples"};
    }
};

// v536 0x012a9580: derivative of the quadratic through Start/Middle/End.
Vec3 slope(World& w, Object* volume, float t) {
    t = std::clamp(t, 0.f, 1.f);
    const auto a = w.get_vec(volume, "Start"), b = w.get_vec(volume, "Middle"), c = w.get_vec(volume, "End");
    Vec3 d{(1-t)*(b.x-a.x) + t*(c.x-b.x), (1-t)*(b.y-a.y) + t*(c.y-b.y),
           (1-t)*(b.z-a.z) + t*(c.z-b.z)};
    const float len = detmath::sqrt(d.x*d.x + d.y*d.y + d.z*d.z);
    return len > 0 ? Vec3{d.x/len, d.y/len, d.z/len} : Vec3{};
}

void spline_slope(Vm& vm, Frame& f, Object* volume, uint8_t* result) {
    const float param = vm.get_float(f);
    vm.finish(f);
    const auto d = slope(*vm.world, volume, param);
    if (result) std::memcpy(result, &d, sizeof d);
}

void closest_on_spline(Vm& vm, Frame& f, Object* volume, uint8_t*) {
    Vec3 pos{}, point{};
    float t = 0;
    vm.get_struct(f, &pos, sizeof pos);
    auto* out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&point));
    auto* param = vm.get_ref(f, reinterpret_cast<uint8_t*>(&t));
    const int given = vm.get_int(f);
    const int hint = vm.last_parm_given() ? given : -1;  // the default of 0x011a7400
    vm.finish(f);
    const Spline path(*vm.world, volume);
    t = me_closest_spline_point(path.points, path.count, pos, point, hint);
    if (out != reinterpret_cast<uint8_t*>(&point)) std::memcpy(out, &point, sizeof point);
    if (param != reinterpret_cast<uint8_t*>(&t)) std::memcpy(param, &t, sizeof t);
}

float relative_extent(float base, float x, float y) {
    const float dominant = std::max(std::fabs(x), std::fabs(y));
    return base * (1.f + .8284270167350769f * dominant *
                           detmath::sqrt(std::max(0.f, 1.f - dominant * dominant)));
}

// 0x011f3c40: how much farther than `base` her cylinder counts from the wall she is at (MoveNormal), from its angle with the
// axes. Without a wall: from the one behind her.
float extent_excess(World& w, Object* pawn, float base) {
    auto n = pc_flat_normal(w.get_vec(pawn, "MoveNormal"));
    if (n.x * n.x + n.y * n.y < 1e-8f) n = pc_flat_normal(axis(w.get_rot(pawn, "Rotation")));
    const float m = pc_max(std::fabs(n.x), std::fabs(n.y)), q = m * m;
    return float(std::sqrt(1. - (q >= 1.f ? 1.f : q)) * m * base * kDiagonal);
}

void calculate_relative_extent(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    const float base = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    const float extent = extent_excess(w, w.get_object(move, "PawnOwner"), base);
    if (result) std::memcpy(result, &extent, sizeof extent);
}

void set_active_move(Vm& vm, Frame& f, Object* node, uint8_t* result) {
    const int32_t index = vm.get_int(f);
    const bool force = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    if (!node || node->package || !w.prop_of(node, "ActiveChildIndex")) vm.fail(&f, "invalid live TdAnimNodeBlendList");
    auto* rt = animtree_runtime_for_object(w, node);
    const uint32_t changed = rt && rt->set_active_move(node, index, force);
    if (result) std::memcpy(result, &changed, sizeof changed);
}

uint8_t wall_leg_placement(World& w, Object* move) {
    auto* pawn = w.get_object(move, "PawnOwner");
    const auto pos = w.get_vec(pawn, "Location");
    auto* cyl = cylinder_of(w, pawn);
    const float r = w.get_float(cyl, "CollisionRadius");
    const float h = w.get_float(cyl, "CollisionHeight");
    const float width = w.get_float(move, "HandPlantExtentCheckWidth") * .5f;
    const float radius = float(support_radius(pc_flat_normal(w.get_vec(pawn, "MoveNormal")), r, true));
    const auto forward = pc_flat_normal(axis(w.get_rot(pawn, "Rotation")));
    const Vec3 lateral = times({forward.y, -forward.x, 0}, r-width);
    const Vec3 center{pos.x, pos.y, pos.z + (h-w.get_float(move, "HangFreeZDistanceCheck"))};
    SweepHit hit{};
    for (Vec3 start : {plus(center, lateral), minus(center, lateral)}) {
        if (!pc_local_trace(w, pawn, hit, plus(start, times(forward, radius+32.f)), start,
                            {width,width,width}, 0x224ce)) continue;
        const Extended d = distance_xy(start, hit.location) - radius;
        w.set_float(move, "DistanceToWallFromFeet", d >= 0 ? float(d) : 0.f);
        return 0;
    }
    return 1;
}

void check_legs(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    const auto type = wall_leg_placement(*vm.world, move);
    if (result) *result = type;
}

// 0x011f2e90: sloped ledges use the supported animation.
bool is_hanging_free(World& w, Object* grab) {
    return w.get_byte(grab, "GrabType") == 1 && !w.get_bool(grab, "bSlopedLedge");
}

void hanging_free(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    const uint32_t free = is_hanging_free(w, move);
    if (result) std::memcpy(result, &free, sizeof free);
}

Object* volume_at(World& w, Vec3 loc, const char* type) {
    const auto* cls = w.linker().find_class(type);
    if (!cls) return nullptr;
    // PC 0x011f9ba0 tests the ledge point with zero extent. The bounding
    // box of a diagonal cable can also cover unrelated rooftops.
    // 8000h volume-only point check, in collision candidate order.
    for (auto* a : w.motion_candidates())
        if (a && a->is_a(cls) && w.is_live(a) && volume_contains_point(w, a, loc)) return a;
    return nullptr;
}

void exclusion_volume(Vm& vm, Frame& f, Object*, uint8_t* result) {
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    vm.finish(f);
    auto* found = volume_at(*vm.world, loc, "TdGame.TdMovementExclusionVolume");
    if (result) std::memcpy(result, &found, sizeof found);
}

struct Lip {
    Vec3 edge{}, normal{}, up{};
    Object* actor = nullptr;
    bool excludes_hands = false, excludes_feet = false;
    Object* volume = nullptr;

    // GOG 0x011f4050. The v536 actor properties really are named
    // bExlude*. PrimitiveComponents use separate bDeny* bits.
    void set_contact(World& w, const SweepHit& hit) {
        auto* owner = w.get_object(hit.component, "Owner");
        actor = owner ? owner : hit.actor;
        auto excluded = [&](const char* flag, const char* deny) {
            return w.get_bool(hit.actor, flag) ||
                   (owner && owner != hit.actor && w.get_bool(owner, flag)) ||
                   w.get_bool(hit.component, deny);
        };
        excludes_hands = excluded("bExludeHandMoves", "bDenyHandMoves");
        excludes_feet = excluded("bExludeFootMoves", "bDenyFootMoves");
    }
};

// Marshal the reflected struct: pointers and packed bools have different
// offsets on host and Vita.
void write_ledge(Vm& vm, Frame& f, Struct* type, uint8_t* out, const Lip& lip) {
    auto put = [&](const char* key, const auto& value) {
        auto* p = type->find_prop(names().make(key));
        if (!p || p->size() != int(sizeof value)) vm.fail(&f, "invalid ledge hit field");
        std::memcpy(out + p->offset, &value, sizeof value);
    };
    put("MoveActor", lip.actor);
    put("MoveNormal", lip.normal);
    put("LedgeLocation", lip.edge);
    put("LedgeNormal", lip.up);
    for (auto* key : {"FeetExcluded", "HandsExcluded"}) {
        auto* p = type->find_prop(names().make(key));
        if (!p || p->pk != PropKind::Bool) vm.fail(&f, "invalid ledge exclusion");
        bool_set(p, out + p->offset, key[0] == 'F' ? lip.excludes_feet : lip.excludes_hands);
    }
}

// The move of the wall that was found, 4 right or 5 left, and 0 for none.
template<bool Side>
uint8_t wall_beside_or_ahead(World& w, Object* pawn, Object* move, uint8_t side, Lip& lip) {
    const auto pos = w.get_vec(pawn, "Location");
    const auto facing = axis(w.get_rot(pawn, "Rotation"));
    const auto body = actor_shape(w,pawn).half_extent;
    const auto v = w.get_vec(pawn, "Velocity");
    const float step = w.get_float(pawn, "MaxStepHeight");
    const float distance = w.get_float(move, Side ? "WallRunningStrafeCheckDistance" :
                                                  "WallRunningForwardCheckDistance");
    const float height = w.get_float(move, "WallRunningMinWallHeight");
    const auto across = [](Vec3 n) { return Vec3{n.y,-n.x,0}; };
    const float sign = side == 4 ? -1.f : 1.f;
    const auto dir = Side ? times(across(facing),sign) : facing;
    auto start = pos;
    float reach = distance;
    auto box = Vec3{body.x,body.x,2.f};
    if constexpr (Side) {
        start.z = (height-2.f)+pos.z-body.z;
    } else {
        static const Vec3 cached = box; // 02056160, initialized on first forward query
        box = cached;
        const float base = w.get_float(pawn,"SpeedMaxBaseVelocity");
        const float excess = pc_max(0.f,float(distance_xy(v,{}))-base);
        reach *= 1.f+((w.get_float(move,"ContextMoveDistanceMultiplier")-1.f)*excess)/
                     (w.get_float(pawn,"GroundSpeed")-base);
    }
    SweepHit hit{};
    if (!pc_local_trace(w,pawn,hit,plus(start,times(dir,reach)),start,box,0x24ce)) return 0;
    const auto first = hit.location, wall = hit.normal;
    const auto illegal = [&] { return dot_zyx(w.get_vec(pawn,"IllegalLedgeNormal"),wall); };
    if constexpr (Side) {
        const auto angle = Extended(w.get_float(move,"WallRunningStrafeStartAngle"))*kRadians;
        if (std::cos(angle) > std::fabs(wide_dot(dir,wall))) return 0;
        if (w.get_float(pawn,"bIllegalLedgeTimer")>0 && illegal()<-.98f) return 0;
        if (dot_zyx(v,times(across(wall),sign))<0) return 0;
        start.z = (step+pos.z)+2.f-body.z;
    } else {
        const float approach = (-wall.x*dir.x-wall.z*dir.z)-wall.y*dir.y;
        auto angle = [&](const char* key) { return std::cos((90.-w.get_float(move,key))*kRadians); };
        if (angle("WallRunningForwardMinStartAngle")>approach ||
            approach>angle("WallRunningForwardMaxStartAngle")) return 0;
        if (w.get_float(pawn,"bIllegalLedgeTimer")>0 && illegal()>.98f) return 0;
        start.z = ((height-2.f)-(1.f-approach)*50.f)+pos.z-body.z;
    }
    if (!pc_local_trace(w,pawn,hit,plus(start,times(dir,reach)),start,box,0x24ce)) return 0;
    const auto n = hit.normal, second = hit.location;
    if constexpr (Side) {
        const auto vertical = minus(first,second);
        if (pc_normal(vertical,(vertical.x*vertical.x+vertical.z*vertical.z)+vertical.y*vertical.y).z<.96f) return 0;
    } else {
        const auto t = across(n);
        if (dot_zyx(v,times(t,dot3(t,facing)<0 ? -1.f : 1.f))<0) return 0;
    }
    const Vec3 offset{second.x-start.x,second.y-start.y,0};
    auto tangent = minus(offset,times(n,-float(std::abs(wide_dot(offset,n)))));
    if (!(dot3(tangent,facing)>0)) tangent = times(tangent,-1);
    const float q = dot3(tangent,tangent);
    if (q>1.e-8f) tangent = times(tangent,detmath::refined_inverse_sqrt(q));
    const auto inward = times(n,-1);
    Vec3 motion;
    if constexpr (Side) {
        motion = plus(times(inward,w.get_float(move,"WallRunningHorisontalAlignSpeed")),
                      times(tangent,w.get_float(move,"WallRunningVelocityStartLimit")));
    } else {
        const auto heading = pc_safe_normal(v,false);
        const float threshold = std::clamp(w.get_float(move,"WallRunningMoveToIntoPositionDegreeThreshold")*
                                           .01111111138f,0.f,1.f);
        const float speed = float(distance_xy(v,{}));
        motion = plus(times(times(inward,speed),pc_max(threshold,dot_zyx(heading,inward))),
                      times(times(tangent,speed),pc_max(threshold,dot3(heading,tangent))));
    }
    const auto aim = pc_flat_normal(motion);
    const float inv = 1.f/dot_zyx(inward,aim);
    start = pos;
    start.z += step*.5f;
    const auto end = plus(start,times(times(aim,distance),inv));
    auto extent = body;
    extent.z -= step*.5f;
    if (!pc_local_trace(w,pawn,hit,end,start,extent,0x24df)) return 0;
    const auto separation = pc_flat_normal(Side ? minus(hit.location,first) : minus(second,hit.location));
    const auto alignment = std::abs(wide_dot(separation,hit.normal));
    if (Side ? alignment >= .1f : alignment > .05) return 0;
    const auto flat = pc_flat_normal(hit.normal);
    float radius = float(support_radius(flat,body.x,true));
    const auto unit = pc_flat_normal(aim);
    const auto projection = std::abs(wide_dot(flat,unit));
    if (projection>0) radius /= float(projection);
    lip = {plus(hit.location,times(unit,radius)),hit.normal,hit.normal};
    lip.set_contact(w,hit);
    return Side ? side : dot_zyx(across(facing),hit.normal)>0 ? 4 : 5;
}

template<bool Side>
void find_wall(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    uint8_t side = Side ? vm.get_byte(f) : 0;
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* type = static_cast<Struct*>(vm.linker().find("TdGame.TdPawn.LedgeHitInfo", "ScriptStruct"));
    uint8_t tmp[128]{};
    if (!type || type->props_size > int(sizeof tmp)) vm.fail(&f, "unexpected LedgeHitInfo");
    auto* out = vm.get_ref(f, tmp);
    vm.finish(f);
    if (result) std::memset(result, 0, Side ? sizeof(uint32_t) : 1);
    Lip lip;
    uint8_t found = 0;
    // TdMove_WallRun.CanDoMove looks beside her first if the hint is a side and her jump began less than 30 units ago. With
    // keep_ours it does so too when the flag made that side "forward".
    if (const uint8_t hint = vm.me_state->side_hint; !Side && me_forward_hint_keep_ours && hint) {
        const auto jumped = minus(w.get_vec(pawn, "Location"), w.get_vec(pawn, "LastJumpLocation"));
        auto* pc = w.get_object(pawn, "Controller");
        if (pc && w.local_player() && pc == w.local_player()->controller() && dot3(jumped, jumped) < 30.f * 30.f)
            found = wall_beside_or_ahead<true>(w, pawn, move, hint == 2 ? 4 : 5, lip);
    }
    if (!found) found = wall_beside_or_ahead<Side>(w, pawn, move, side, lip);
    if (!found) return;
    write_ledge(vm, f, type, out, lip);
    if (result) *result = Side ? 1 : found;
}

void set_ledge_result(World& w, Object* pawn, int32_t value) {
    auto* p = w.prop_of(pawn, "MoveLedgeResult");
    if (!p || p->pk != PropKind::Int) throw VmError{"unexpected TdPawn.MoveLedgeResult"};
    std::memcpy(pawn->props + p->offset, &value, sizeof value);
}

int plant(World&, Object*, Lip&, Vec3, Rot3, float, bool);

bool possible_hand_plant(World& w, Object* pawn, Object* move) {
    const auto n = w.get_vec(pawn, "MoveNormal");
    auto origin = plus(w.get_vec(pawn, "MoveLedgeLocation"), times(n, actor_shape(w, pawn).half_extent.x));
    origin.z += 215.f;
    Lip lip{};
    const int code = plant(w, move, lip, origin, w.get_rot(pawn, "Rotation"),
                           w.get_float(move, "HandPlantCheckDistance"), true);
    set_ledge_result(w, pawn, code);
    if (code == 2) w.set_vec(move, "PossibleEdgeDestination", lip.edge);
    return code == 2;
}

void detect_hand_plant(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    const uint32_t found = possible_hand_plant(w, w.get_object(move, "PawnOwner"), move);
    if (result) std::memcpy(result, &found, sizeof found);
}

// UTdMove::FindLedge (0x011f4160, ex=false -> 0/1) and
// UTdMove::FindLedgeEx (0x011f47a0, ex=true -> 0/1/2).
// Reuses one local SweepHit so miss semantics (Time=1, Actor=null, retaining
// Location and Component) match PC 0x011f4f98.
// No script runs between its casts. A caller with several probes passes its batch.
// The PC casts for free room at the start (ex) before it casts at the wall.
// Both must answer well, and in the air there is mostly no wall. So the wall
// comes first here, unless `room_first`.
int32_t ledge_answer(World& w, Object* pawn, Vec3 start, Vec3 end, Vec3 extent, bool ex, Lip& lip,
                     uint64_t batch, bool room_first) {
    if (!pawn || !collision_world()) return 0;
    if (!batch) batch = collision_world()->next_probe_batch();
    const float depth = w.get_float(pawn, "LedgeFindDepth");
    const Vec3 d{end.x - start.x, end.y - start.y, end.z - start.z};
    const Vec3 dir = pc_flat_normal(pc_safe_normal(d, /*zyx_order=*/true));
    SweepHit hit{};
    const auto room = [&] {
        SweepHit above{};
        const float h = extent.z - 1.f;
        return !pc_local_trace(w, pawn, above,
                               {start.x, start.y, start.z + h},
                               {start.x, start.y, start.z - h},
                               {extent.x, extent.y, 1.f}, 0x24c6, batch) ||
               !(above.time > 0.f);
    };
    if (ex && room_first && !room()) return 0;
    if (!pc_local_trace(w, pawn, hit, end, start, extent, 0x24ce, batch) || !(hit.time > 0.f)) return 0;
    if (ex && !room_first && !room()) return 0;
    const Vec3 wall = hit.normal;
    const Vec3 n = pc_flat_normal(wall);
    float reach = float(support_radius(n, extent.x, true));
    const Extended dot_abs = std::fabs(Extended(n.x)*dir.x +
                                      (Extended(n.z)*dir.z + Extended(dir.y)*n.y));
    const float dot_abs_f = float(dot_abs);
    if (dot_abs > 0.0) reach /= dot_abs_f;
    Vec3 lip_pos{hit.location.x + dir.x * reach,
                 hit.location.y + dir.y * reach,
                 hit.location.z + dir.z * reach};
    Vec3 a{lip_pos.x - n.x * depth, lip_pos.y - n.y * depth, lip_pos.z - n.z * depth + extent.z};
    Vec3 b{a.x, a.y, a.z - extent.z * 2.f};
    bool point_hit = pc_local_trace(w, pawn, hit, b, a, {}, 0x24ce, batch);
    if (!ex && (!point_hit || !(hit.time > 0.f))) return 0;
    if (ex && point_hit && !(hit.time > 0.f)) {
        a.z -= (a.z - b.z) * 0.5f;
        if (!pc_local_trace(w, pawn, hit, b, a, {}, 0x24ce, batch)) return 0;
        point_hit = (hit.time > 0.f);
    }
    lip_pos.z = hit.location.z;
    lip = {lip_pos, wall, point_hit ? hit.normal : wall};
    lip.set_contact(w, hit);
    return ex ? (point_hit ? 2 : 1) : 1;
}

int32_t query_ledge(World& w, Object* pawn, Vec3 start, Vec3 end, Vec3 extent, bool ex, Lip& lip,
                    uint64_t batch = 0) {
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_CHECK_LEDGE") != nullptr;
    if (check && ex) {
        struct Audit {
            unsigned long long asked = 0, found = 0;
            ~Audit() { std::fprintf(stderr, "ME_CHECK_LEDGE asked=%llu found=%llu differences=0\n", asked, found); }
        };
        static Audit audit;
        Lip whole = lip;
        const int32_t old = ledge_answer(w, pawn, start, end, extent, ex, whole, batch, true);
        const int32_t code = ledge_answer(w, pawn, start, end, extent, ex, lip, batch, false);
        ++audit.asked;
        audit.found += code != 0;
        const auto same = [](Vec3 a, Vec3 b) { return !std::memcmp(&a, &b, sizeof a); };
        if (code != old || !same(lip.edge, whole.edge) || !same(lip.normal, whole.normal) || !same(lip.up, whole.up) ||
            lip.actor != whole.actor || lip.excludes_hands != whole.excludes_hands ||
            lip.excludes_feet != whole.excludes_feet || lip.volume != whole.volume)
            throw std::logic_error("ledge search changed its answer");
        return code;
    }
#endif
    return ledge_answer(w, pawn, start, end, extent, ex, lip, batch, ledge_order_slow);
}

template<bool Ex>
void find_ledge_native(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    auto* type = static_cast<Struct*>(vm.linker().find("TdGame.TdPawn.LedgeHitInfo", "ScriptStruct"));
    uint8_t tmp[128]{};
    if (!type || type->props_size > int(sizeof tmp)) vm.fail(&f, "unexpected LedgeHitInfo");
    auto* out = vm.get_ref(f, tmp);
    Vec3 start{}, end{}, extent{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    vm.get_struct(f, &extent, sizeof extent);
    vm.finish(f);
    auto& w = *vm.world;
    Lip lip{};
    const int32_t code = query_ledge(w, w.get_object(move, "PawnOwner"), start, end, extent, Ex, lip);
    if (code != 0) write_ledge(vm, f, type, out, lip);
    if (result) std::memcpy(result, &code, sizeof code);
}

// PlayerTick and the subsequent RMM_Accel physics callback need the
// current session's brushes and retained clips only during this tick.
struct ParkourTick {
    MeWorld& session;
    const MeLadders& ladders;
    MeParkourInput& input;
    Object* pawn;
    static thread_local const ParkourTick* current;
    const ParkourTick* previous;
    ParkourTick(MeWorld& s, const MeLadders& l, MeParkourInput& i, Object* p)
        : session(s), ladders(l), input(i), pawn(p), previous(current) { current = this; }
    ~ParkourTick() { current = previous; }
};
thread_local const ParkourTick* ParkourTick::current = nullptr;

void grab_transfer(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 scratch[4]{};
    uint8_t* out[4];
    for (int i = 0; i < 4; ++i) out[i] = vm.get_ref(f, reinterpret_cast<uint8_t*>(&scratch[i]));
    vm.finish(f);
    const uint32_t no = 0;
    if (result) std::memcpy(result, &no, sizeof no);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* pc = w.get_object(pawn, "Controller");
    if (!pc) return;
    // 0x0120c1a0: a grip without a wall for the feet only follows the stick up. Then discard
    // hints outside the controller's view sector.
    const auto view = w.get_rot(pc, "Rotation");
    const auto facing = w.get_rot(pawn, "Rotation");
    const int yaw = signed_yaw(view.yaw - facing.yaw);
    auto* grab = move_at(w, pawn, 3);
    auto hint = w.get_byte(pawn, "MoveActionHint");
    if (hint != 3 && w.get_byte(pawn, "MovementState") != 21 && is_hanging_free(w, grab)) hint = 0;
    if ((hint == 3 && std::abs(yaw) > 8192) || (hint == 1 && (yaw < -16384 || yaw > 8192)) ||
        (hint == 2 && (yaw < -8192 || yaw > 16384)) || hint > 3) hint = 0;
    Vec3 ladder[3];
    auto* q = ParkourTick::current;
    if (q && &q->session.world == &w && q->ladders.transfer(q->session, pawn, move, hint, ladder)) {
        w.set_byte(move, "TransferHint", hint);
        for (int i = 0; i < 3; ++i) std::memcpy(out[i], &ladder[i], sizeof(Vec3));
        if (result) put_bool(result, true);
        return;
    }
    // 0x01208060. Without a hint the view chooses the direction. The search starts at the hands,
    // from a ledge and from a ladder alike. A second press of jump during a transfer runs it
    // again, and the script then takes the result as the end of the transfer under way.
    if (!hint && signed_yaw(view.pitch - facing.pitch) > 4096 && std::abs(yaw) < 8192) hint = 3;
    w.set_byte(move, "TransferHint", hint);
    const auto body = actor_shape(w, pawn->cls->cdo).half_extent;
    auto origin = w.get_vec(pawn, "Location");
    if (hint == 3) origin.z += 2 * body.z;
    Rot3 direction = hint ? facing : view;
    if (hint == 1) direction.yaw -= 16384;
    if (hint == 2) direction.yaw += 16384;
    Lip lip{};
    const float reach = hint == 3 ? 2 * body.x : w.get_float(move, "Allowed2DTransferDistance");
    if (plant(w, move, lip, origin, direction, reach, false) != 2) {
        w.set_bool(pawn, "bFoundLedge", false);
        return;
    }
    if (hint == 3) {
        const float rise = lip.edge.z - w.get_vec(pawn, "MoveLedgeLocation").z;
        if (rise < 1.f || rise > w.get_float(move, "AllowedZTransferDistance")) return;
    } else if (dot_zyx(lip.normal, w.get_vec(pawn, "MoveNormal")) > .99f) return;
    const auto n = pc_flat_normal(lip.normal);
    // The angle is the one of the wall she leaves.
    const float distance = extent_excess(w, pawn, body.x) + body.x;
    const Vec3 dest{lip.edge.x + distance * n.x, lip.edge.y + distance * n.y,
                    lip.edge.z - w.get_vec(grab, "GrabDesiredLedgeOffset").z};
    const Vec3 values[]{dest, n, lip.edge, lip.up};
    for (int i = 0; i < 4; ++i) std::memcpy(out[i], &values[i], sizeof(Vec3));
    w.set_bool(pawn, "bFoundLedge", true);
    w.set_byte(move, "TransferMove", 14);
    if (result) put_bool(result, true);
}

void publish_ledge(World& w, Object* pawn, const Lip& lip) {
    w.set_vec(pawn, "MoveLedgeLocation", lip.edge);
    w.set_vec(pawn, "MoveNormal", lip.normal);
    w.set_vec(pawn, "MoveLedgeNormal", lip.up);
}

// 012053A0. Contact metadata is always published on success, even for
// callers passing local output vectors (IntoGrab and Grab).
int plant(World& w, Object* move, Lip& out, Vec3 origin, Rot3 rotation, float reach, bool retry) {
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* defaults = cylinder_of(w, pawn->cls->cdo);
    const auto flat = pc_flat_normal(axis(rotation));
    auto forward = flat;
    if (w.get_bool(move, "bCheckForEdgeInVelDir"))
        forward.z += pc_safe_normal(w.get_vec(pawn, "Velocity"), false).z;
    const Vec3 side{flat.y, -flat.x, 0.f};
    const float width = w.get_float(move, "HandPlantExtentCheckWidth")*.5f;
    const Vec3 extent{width, width, w.get_float(move, "HandPlantExtentCheckHeight")};
    const auto lateral = times(side, w.get_float(defaults, "CollisionRadius")-width);
    const float height = w.get_float(move, "HandPlantCheckHeight")-w.get_float(defaults, "CollisionHeight");
    const uint64_t batch = collision_world() ? collision_world()->next_probe_batch() : 0;
    auto probe = [&](Vec3 start, Lip& hit) {
        start.z += height;
        return query_ledge(w, pawn, start, plus(start, times(forward, reach)), extent, true, hit, batch);
    };
    for (int pass = 0; pass < 1 + 2*int(retry); ++pass) {
        const auto shift = times(side, 30.f);
        const auto center = pass == 0 ? origin : pass == 1 ? minus(origin, shift) : plus(origin, shift);
        Lip a{}, b{};
        const int code = probe(minus(center, lateral), a);
        // Both retail retry filters use the same component (01205A91).
        if (!code || (pass && .98f > a.normal.z) || a.normal.z > .2f) continue;
        if (w.get_float(pawn, "bIllegalLedgeTimer") > 0 &&
            dot_zyx(w.get_vec(pawn, "IllegalLedgeNormal"), a.normal) > .98f) continue;
        if (code == 2 ? a.excludes_hands : a.excludes_feet) continue;
        a.volume = volume_at(w, a.edge, "TdGame.TdMovementExclusionVolume");
        if (a.volume && w.get_bool(a.volume, code == 2 ? "bExcludeHandMoves" : "bExludeFootMoves")) return 0;
        if (probe(plus(center, lateral), b) != code) continue;
        const auto diff = minus(b.edge, a.edge);
        const auto unit = pc_normal(diff, (diff.x*diff.x + diff.z*diff.z) + diff.y*diff.y);
        if (std::fabs((Extended(unit.x)*a.up.x + Extended(unit.z)*a.up.z) + Extended(unit.y)*a.up.y) > .25f) return 0;
        if (b.normal.z > .2f || .99f > std::fabs(wide_dot(a.up, b.up)) ||
            .95f > std::fabs(wide_dot(a.normal, b.normal)) ||
            std::fabs(wide_dot(pc_flat_normal(a.normal), pc_flat_normal(diff))) > .25f) continue;
        out = a;
        out.edge = plus(a.edge, times(diff, .5f));
        w.set_object(pawn, "MovementActor", a.actor);
        w.set_bool(pawn, "bFoundLedgeExcludesHandMoves", a.excludes_hands);
        w.set_bool(pawn, "bFoundLedgeExcludesFootMoves", a.excludes_feet);
        w.set_object(pawn, "MovementExclusionVolume", a.volume);
        return code;
    }
    return 0;
}

Extended wide_zyx(Vec3 a, Vec3 b) {
    return (Extended(a.z)*b.z + Extended(a.y)*b.y) + Extended(a.x)*b.x;
}

// +128 is a predicate, distinct from both OnCanDoMove and post-physics.
bool can_wall_climb(World& w, Object* climb) {
    if (!apt::is_a(climb, "TdMove_WallClimb")) return false;
    auto* pawn = w.get_object(climb, "PawnOwner");
    auto* pc = w.get_object(pawn, "Controller");
    if (!pc || w.get_byte(pawn, "MoveActionHint") != 3) return false;
    const auto pos = w.get_vec(pawn, "Location"), edge = w.get_vec(pawn, "MoveLedgeLocation");
    const auto d = minus(pos, edge);
    const float limit = w.get_float(climb, "WallClimbingMaxDistance2D");
    if (d.y*d.y + d.x*d.x > limit*limit) return false;
    if (apt::property(pawn, "MoveLedgeResult").as<int32_t>(PropKind::Int) == 2) {
        auto* cyl = cylinder_of(w, pawn);
        const float h = w.get_float(cyl, "CollisionHeight");
        if (w.get_float(climb, "MinWallHeight") > (edge.z-pos.z)+h) return false;
        const auto dir = pc_flat_normal(axis(w.get_rot(pawn, "Rotation")));
        const Vec3 start{pos.x, pos.y, (h-64.f)+pos.z};
        const auto n = pc_flat_normal(w.get_vec(pawn, "MoveNormal"));
        const float reach = float(support_radius(n, w.get_float(cyl, "CollisionRadius"), false)+8);
        SweepHit hit{};
        if (!pc_local_trace(w, pawn, hit, plus(start, times(dir, reach)), start, {}, 0x224ce) ||
            w.get_bool(hit.actor, "bExludeFootMoves") || w.get_bool(hit.component, "bDenyFootMoves")) return false;
    }
    const auto v = w.get_vec(pawn, "Velocity");
    const float speed = w.get_float(climb, "WallClimbingVelocityStartLimit");
    if (speed*speed > v.x*v.x + v.y*v.y || 0 >= v.z) return false;
    const auto view = pc_flat_normal(axis(w.get_rot(pc, "Rotation")));
    if (0 > dot_zyx(pc_flat_normal(v), view)) return false;
    const auto n = pc_flat_normal(w.get_vec(pawn, "MoveNormal"));
    return !(std::cos(Extended(w.get_float(climb, "WallClimbingVerticalStartAngle"))*kRadians) >
             std::fabs(wide_zyx(n, times(view, -1))));
}

bool can_reach_grab(World& w, Object* grab) {
    if (!apt::is_a(grab, "TdMove_IntoGrab")) return false;
    auto* pawn = w.get_object(grab, "PawnOwner");
    if (w.get_float(pawn, "EvadeTimer") > 0) return false;
    const auto pos = w.get_vec(pawn, "Location"), edge = w.get_vec(pawn, "MoveLedgeLocation");
    const float goal = edge.z-w.get_vec(grab, "GrabDesiredLedgeOffset").z;
    const Vec3 d{edge.x-pos.x, edge.y-pos.y, goal-pos.z};
    const auto n = pc_flat_normal(d), v = w.get_vec(pawn, "Velocity");
    float k = ((v.y*n.y + n.x*v.x) + n.z*0.f)*.005f;
    if (!(k >= .4f)) k = .4f;
    else if (!(1 >= k)) k = 1;
    const float reach = w.get_float(grab, "IntoGrabMaxDistance")*k;
    if ((d.z*d.z + d.x*d.x) + d.y*d.y > reach*reach) return false;
    if (v.z >= 0 && (edge.z > w.get_float(cylinder_of(w, pawn), "CollisionHeight")+pos.z ||
                     w.get_byte(pawn, "MovementState") != 6)) return false;
    if (0 > edge.z-pos.z ||
        w.get_float(grab, "GrabMinGrabableZNormal") > w.get_vec(pawn, "MoveLedgeNormal").z) return false;
    const auto wall = w.get_vec(pawn, "MoveNormal");
    if (std::cos(Extended(w.get_float(grab, "IntoGrabMaxAngle"))*kRadians) >
        wide_zyx(times(wall, -1.f), axis(w.get_rot(pawn, "Rotation")))) return false;
    if (w.get_float(grab, "IntoGrabMinInitialAlignSpeed") >
        dot_zyx(v, minus({-0.f,-0.f,-0.f}, wall))) return false;
    if (0 > v.z && goal > pos.z) return false;
    auto* volume = volume_at(w, edge, "TdGame.TdMovementVolume");
    return !volume || !volume->is_a(w.linker().find_class("Engine.PhysicsVolume"));
}

bool nearly_still(Vec3 v) {
    return std::fabs(v.x) < .0001f && std::fabs(v.y) < .0001f && std::fabs(v.z) < .0001f;
}

// 012063F0 passes local vectors. +128 still sees the previous ledge.
void adjust_grab(World& w, Object* pawn, Object* grab) {
    if (nearly_still(w.get_vec(pawn, "Velocity")) || w.get_byte(pawn, "OldMovementState") == 31) return;
    const auto pos = w.get_vec(pawn, "Location");
    const auto rotation = w.get_rot(pawn, "Rotation");
    Lip lip{};
    const int code = plant(w, grab, lip, pos, rotation, w.get_float(grab, "HandPlantCheckDistance"), true);
    set_ledge_result(w, pawn, code);
    if (code != 2 || !can_reach_grab(w, grab)) return;
    if (!(distance_xy(pos, w.get_vec(pawn, "MoveLocation")) > w.get_float(grab, "MinGrabLedgeAdjustDistance"))) return;
    publish_ledge(w, pawn, lip);
    const float radius = w.get_float(cylinder_of(w, pawn), "CollisionRadius");
    const auto n = pc_flat_normal(lip.normal);
    const auto basis = .0001 >= distance_xy(n, {}) ? times(pc_flat_normal(axis(rotation)), -1.f) : n;
    const float m = pc_max(std::fabs(basis.x), std::fabs(basis.y)), q = m*m;
    const float extra = float(std::sqrt(1.-(q >= 1 ? 1.f : q))*m*radius*kDiagonal);
    lip.edge.z -= w.get_vec(grab, "GrabDesiredLedgeOffset").z;
    const auto target = plus(lip.edge, times(n, extra+radius));
    w.set_vec(grab, "PreciseLocation", target);
    w.set_vec(pawn, "MoveLocation", target);
}

void check_auto_moves(World& w, Object* pawn, Object* move) {
    if (nearly_still(w.get_vec(pawn, "Velocity")) ||
        w.get_byte(w.get_object(pawn, "MyWeapon"), "WeaponType") == 1) return;
    auto eligible = [&](int slot) {
        bool ok = false;
        w.event_parms(move_at(w, pawn, slot), "OnCanDoMove", {}, [&](Function* fn, const uint8_t* params) {
            if (auto* p = fn->return_prop) ok = bool_get(p, params + p->offset);
        });
        pawn = w.get_object(move, "PawnOwner");
        return ok;
    };
    if (w.get_bool(move, "bCheckForWallClimb") && eligible(40)) {
        auto* run = move_at(w, pawn, 40);
        if (apt::is_a(run, "TdMove_WallRun")) {
            set_move(w, pawn, w.get_byte(run, "NextMove"));
            return;
        }
    }
    set_ledge_result(w, pawn, 0);
    if (!(w.get_float(move, "MoveActiveTime") > w.get_float(move, "bDelayTimeCheckAutoMoves")) ||
        !(w.get_bool(move, "bCheckForWallClimb") || w.get_bool(move, "bCheckForVaultOver") ||
          w.get_bool(move, "bCheckForGrab"))) return;
    Lip lip{};
    const int code = plant(w, move, lip, w.get_vec(pawn, "Location"), w.get_rot(pawn, "Rotation"),
                           w.get_float(move, "HandPlantCheckDistance"), true);
    if (code) publish_ledge(w, pawn, lip);
    set_ledge_result(w, pawn, code);
    if (!code) return;
    if (w.get_bool(move, "bCheckForWallClimb") && can_wall_climb(w, move_at(w, pawn, 6))) {
        set_move(w, pawn, 6);
        return;
    }
    if (code != 2) return;
    w.event(move, "FoundReachableHandPlant");
    pawn = w.get_object(move, "PawnOwner");
    w.set_bool(pawn, "bFoundLedge", true);
    for (int slot : {81, 9}) {
        if (w.get_bool(move, "bCheckForVaultOver") && eligible(slot)) {
            set_move(w, pawn, slot);
            return;
        }
    }
    if (w.get_bool(move, "bCheckForGrab") && can_reach_grab(w, move_at(w, pawn, 14)))
        set_move(w, pawn, 14);
}

// UTdMove_Grab (01207A70). Actor integration follows the pre hook.
void advance_shimmy(World& w, Object* pawn, Object* move, float dt) {
    if (!move) return;
    const auto shimmy = w.get_byte(move, "CurrentShimmyMove");
    if (shimmy == 2) return;  // corner motion comes from the animation root
    const float speed = w.get_float(move, "ShimmyVelocity");
    auto abort = [&](bool force) {
        if (force) w.set_float(move, "ShimmyVelocity", 0.f);
        w.event_parms(move, "AbortShimmy", [&](Function* fn, uint8_t* params) {
            auto* p = fn->find_prop(names().make("bForceVelStop"));
            if (!p || p->pk != PropKind::Bool) throw VmError{"unexpected AbortShimmy signature"};
            bool_set(p, params + p->offset, force);
        });
    };
    const bool left = speed < 0.f;
    const uint8_t action = left ? 12 : 14;
    const auto type = wall_leg_placement(w, move);
    const auto old_type = w.get_byte(move, "GrabType");
    if (type != old_type) {
        w.set_byte(move, "GrabType", type);
        w.set_byte(move, "PreviousGrabType", old_type);
        w.event_parms(move, "UpdateGrabType", [&](Function* fn, uint8_t* params) {
            auto* p = fn->find_prop(names().make("bMovingLeft"));
            if (!p || p->pk != PropKind::Bool) throw VmError{"unexpected UpdateGrabType signature"};
            bool_set(p, params + p->offset, left);
        });
    }
    pawn = w.get_object(move, "PawnOwner");
    const auto rot = w.get_rot(pawn, "Rotation");
    const auto dir = pc_flat_normal(times(axis(rot, 1), left ? -1.f : 1.f));
    const auto from = plus(w.get_vec(pawn, "Location"), times(dir, 5.f));
    Lip lip{};
    if (plant(w, move, lip, from, rot, 30.f, false) != 2) {
        auto corner_action = [&](Function* fn, uint8_t* params) {
            auto* p = fn->find_prop(names().make("ShimmyAction"));
            if (!p || p->pk != PropKind::Byte) throw VmError{"unexpected ShimmyAction signature"};
            params[p->offset] = action;
        };
        bool can = false;
        w.event_parms(move, "CanShimmyAroundCorner", corner_action, [&](Function* fn, const uint8_t* params) {
            if (auto* p = fn->return_prop) can = bool_get(p, params + p->offset);
        });
        if (can) {
            auto target = w.get_vec(move, "TargetLocation");
            const auto turn = apt::property(move, "TargetYaw").as<int32_t>(PropKind::Int);
            if (plant(w, move, lip, target, {0, signed_yaw(turn), 0},
                      w.get_float(move, "HandPlantCheckDistance"), false) == 2) {
                publish_ledge(w, w.get_object(move, "PawnOwner"), lip);
                const auto offset = w.get_vec(move, "GrabDesiredLedgeOffset");
                const float extent = offset.x + w.get_float(move, "RelativeExtent");
                target = {lip.edge.x + extent * lip.normal.x, lip.edge.y + extent * lip.normal.y,
                          lip.edge.z + extent * lip.normal.z - offset.z};
                w.set_vec(move, "TargetLocation", target);
                abort(false);
                w.event_parms(move, "StartShimmyAroundCorner", corner_action);
                return;
            }
        }
        abort(true);
    } else if (.98f > dot_zyx(w.get_vec(pawn, "MoveNormal"), lip.normal)) {
        abort(true);
    } else {
        publish_ledge(w, pawn, lip);
    }
    const float signed_speed = w.get_float(move, "ShimmyVelocity");
    if (!(std::fabs(signed_speed) > 0)) return;
    pawn = w.get_object(move, "PawnOwner");
    const auto right = pc_flat_normal(axis(w.get_rot(pawn, "Rotation"), 1));
    const float weight = w.get_float(w.get_object(move, "CustomAnimNode"), "NodeTotalWeight");
    w.set_vec(pawn, "Velocity", times(right, weight*signed_speed));
    const float remaining = w.get_float(move, "ShimmyTime") - dt;
    w.set_float(move, "ShimmyTime", remaining);
    if (0 > remaining && .0001 > double(signed_speed)) abort(false);
}


// 011FCE10. Arrival uses rounded x87 lengths. Motion starts from new
// binary32 differences and is independent of the pawn physics mode.
void aim_precise(World& w, Object* pawn, Object* move, float dt) {
    const auto goal = w.get_vec(move, "PreciseLocation"), pos = w.get_vec(pawn, "Location");
    const auto mode = w.get_byte(move, "PreciseLocationInterpMode");
    const Extended x = Extended(goal.x)-pos.x, y = Extended(goal.y)-pos.y, z = Extended(goal.z)-pos.z;
    const float d3 = float(std::sqrt((z*z + y*y) + x*x)), d2 = float(std::sqrt(y*y + x*x));
    if (!((mode == 1 ? d2 : d3) > 2.f)) {
        w.set_bool(move, "bReachedPreciseLocation", true);
        return;
    }
    if (mode > 4) return;
    const auto delta = minus(goal, pos);
    const float speed = w.get_float(move, "PreciseLocationSpeed");
    if (mode < 2) {
        const auto dir = mode ? pc_flat_normal(delta) : pc_safe_normal(delta, true);
        w.set_vec(pawn, "Velocity", times(dir, pc_min((mode ? d2 : d3)/dt, speed)));
        w.set_vec(pawn, "Acceleration", {});
        return;
    }
    const float inv = 1.f/dt, u = pc_min(inv*d2, speed);
    auto v = times(pc_flat_normal(delta), u);
    v.z = w.get_vec(pawn, "Velocity").z;
    w.set_vec(pawn, "Velocity", v);
    const float h = delta.z;
    if (mode == 4) {
        w.set_vec(pawn, "Acceleration", {0, 0, w.get_vec(pawn, "Acceleration").z});
        if (!(0 > v.z)) return;
        if (!(goal.z > pos.z)) {
            if (!(dt*speed > d2)) return;
            v.z = pc_max(h*inv, v.z);
            const auto end = plus(pos, times(v, dt));
            auto* c = apt::property(pawn, "CollisionComponent").object();
            Vec3 extent = actor_shape(w, pawn).half_extent;
            if (apt::is_a(c, "CylinderComponent")) {
                const float r = w.get_float(c, "CollisionRadius");
                extent = {r, r, w.get_float(c, "CollisionHeight")};
            }
            if (!me_movement_trace_for_blocking(w, pawn, end, pos, extent)) {
                v.z = float(Extended(v.z)-Extended(me_pawn_gravity_wide(w, pawn))*dt);
                w.set_vec(pawn, "Velocity", v);
                return;
            }
        }
        w.set_bool(move, "bUsePreciseLocation", false);
        w.set_bool(move, "bReachedPreciseLocation", false);
        w.set_bool(move, "bDelayRotationAndLocationCallback", false);
        w.event(move, "FailedToReachPreciseLocation");
        return;
    }
    const Extended gravity = std::fabs(Extended(me_pawn_gravity_wide(w, pawn)));
    const float g = float(gravity);
    if (mode == 2) {
        if (h >= 0) {
            const float cap = d2 > 0 ? (u/d2)*(h*2.f) : 640.f;
            v.z = pc_min(inv*h, cap);
        } else {
            const float t = d2/u;
            const float a = d2 > 0 ? ((h-t*v.z)*2.f)/(t*t) : -0.f-g;
            v.z = pc_max(inv*h, a*dt+v.z);
        }
    } else {
        const float t = d2/u;
        if (t > dt) v.z = h/t + (t*g)*.5f;
        else if (h > 0) v.z = pc_min(inv*h, float(2*(std::sqrt(h/gravity)*gravity)));
        else v.z = pc_max(inv*h, v.z-g*dt);
    }
    w.set_vec(pawn, "Velocity", v);
    w.set_vec(pawn, "Acceleration", {});
}

void tick_move_timer(World& w, Object* move, float dt, bool landing = false) {
    // TdMove 0x011f2cf0 decrements Timer, zeroes it and dispatches OnMoveTimer
    // when 0 >= left, then reloads and increments MoveActiveTime.
    const float timer = w.get_float(move, "Timer");
    if (timer > 0.f) {
        const float left = timer - dt;
        w.set_float(move, "Timer", left);
        if (0 >= left) {
            w.set_float(move, "Timer", 0.f);
            w.event(move, "OnMoveTimer");
        }
    }
    const float age = w.get_float(move, "MoveActiveTime");
    w.set_float(move, "MoveActiveTime", landing ? dt+age : age+dt);
}

void tick_precise(World& w, Object* pawn, Object* move, float dt);

// UTdPhysicsMove::CheckForSoftLandingTrace (PC 0x011f9970).
bool soft_landing_trace(World& w, Object* pawn, Vec3& out_location) {
    if (!pawn || !collision_world()) return false;
    Vec3 acc = w.get_vec(pawn, "Acceleration");
    acc.z = me_pawn_gravity_z(w, pawn);
    const Vec3 vel = w.get_vec(pawn, "Velocity");
    auto* cyl = cylinder_of(w, pawn);
    const float h = cyl ? w.get_float(cyl, "CollisionHeight") : 0.f;
    Vec3 start = w.get_vec(pawn, "Location");
    start.z -= h;
    const Vec3 end{start.x + (vel.x * 2.f + (acc.x * 4.f) * 0.5f),
                   start.y + (vel.y * 2.f + (acc.y * 4.f) * 0.5f),
                   start.z + (vel.z * 2.f + (acc.z * 4.f) * 0.5f)};
    SweepHit hit{};
    if (!pc_local_trace(w, pawn, hit, end, start, {}, 0x24ce)) return false;
    if (!(hit.normal.z > 0.9f)) return false;
    if (!is_soft_landing_hit(w, hit)) return false;
    out_location = hit.location;
    return true;
}

// UTdPhysicsMove::PrePerformPhysics (PC 0x01206df0): runs precisePre first,
// then tests SoftLanding, Falling, and UncontrolledFalling in priority order.
void physics_pre_move(World& w, Object* pawn, Object* move, float dt) {
    tick_precise(w, pawn, move, dt);
    Object* p = w.get_object(move, "PawnOwner");
    if (!p) return;
    if (w.get_bool(move, "bCheckForSoftLanding") &&
        (w.get_float(move, "SoftLandingZSpeedThreshold") > w.get_vec(p, "Velocity").z) &&
        !w.get_bool(p, "bIsUsingRootRotation")) {
        Vec3 hit_loc{};
        if (soft_landing_trace(w, p, hit_loc)) {
            p = w.get_object(move, "PawnOwner");
            auto* cyl = cylinder_of(w, p);
            const float h = cyl ? w.get_float(cyl, "CollisionHeight") : 0.f;
            if (p && std::fabs(double(hit_loc.z) - double(w.get_vec(p, "Location").z)) > double(h) * 2.0) {
                if (Object* soft = move_at(w, p, 78); soft && apt::is_a(soft, "TdMove_SoftLanding")) {
                    set_move(w, p, 78);
                    return;
                }
            }
        }
    }
    if (w.get_bool(move, "bCheckExitToFalling")) {
        p = w.get_object(move, "PawnOwner");
        if (p && (w.get_float(move, "ExitToFallingZSpeed") > w.get_vec(p, "Velocity").z)) {
            set_move(w, p, 2);
            return;
        }
    }
    if (w.get_bool(move, "bCheckExitToUncontrolledFalling")) {
        p = w.get_object(move, "PawnOwner");
        if (p && ((w.get_float(p, "EnterFallingHeight") - w.get_vec(p, "Location").z) >
                  w.get_float(p, "FallingUncontrolledHeight"))) {
            set_move(w, p, 72);
            return;
        }
    }
}

void barge_abort_check(World& w, Object* move) {
    Object* p = w.get_object(move, "PawnOwner");
    if (p && w.get_byte(p, "MoveActionHint") == 4 &&
        !w.get_bool(move, "bHasDealtDamage") && w.get_bool(move, "bBargeWithHands"))
        w.event(move, "AbortBarge");
}

// UTdMove_AirBarge::PrePerformPhysics (PC 0x01209110..0x012093fd).
void airbarge_pre_move(World& w, Object* pawn, Object* move, float dt) {
    physics_pre_move(w, pawn, move, dt);
    barge_abort_check(w, move);
    // AirBarge continues through boost and PreCollisionVelocity even after AbortBarge.
    const float boost_left = w.get_float(move, "HeightBoostLeft");
    if (boost_left > 0.f) {
        const float dz = (w.get_float(move, "TotalHeightBoost") /
                          w.get_float(move, "HeightBoostDuration")) * dt;
        w.set_float(move, "HeightBoostLeft", boost_left - dz);
        if (Object* p = w.get_object(move, "PawnOwner")) {
            const Vec3 loc = w.get_vec(p, "Location");
            const Vec3 center{loc.x, loc.y, loc.z + 30.f};
            auto* cyl = cylinder_of(w, p);
            const Vec3 ext = cyl ? Vec3{w.get_float(cyl, "CollisionRadius"),
                                        w.get_float(cyl, "CollisionRadius"),
                                        w.get_float(cyl, "CollisionHeight")}
                                 : Vec3{};
            if (!me_box_meets_world(w, p, center, ext)) {
                move_actor_delta(w, p, {0.f, 0.f, dz});
            } else {
                Vec3 v = w.get_vec(p, "Velocity");
                if (!(0.f >= v.z)) {
                    v.z = 0.f;
                    w.set_vec(p, "Velocity", v);
                }
            }
        }
    }
    const Vec3 pre_vel = w.get_vec(move, "PreCollisionVelocity");
    if (pre_vel.x != 0.f || pre_vel.y != 0.f || pre_vel.z != 0.f) {
        if (Object* p = w.get_object(move, "PawnOwner"))
            w.set_vec(p, "Velocity", {pre_vel.x * 0.5f, pre_vel.y * 0.5f, pre_vel.z * 0.5f});
        w.set_vec(move, "PreCollisionVelocity", {});
    }
}

// UTdMove_RumpSlide::PrePerformPhysics (PC 0x01208d70).
void rumpslide_pre_move(World& w, Object* pawn, Object* move, float dt) {
    physics_pre_move(w, pawn, move, dt);
    Object* p = w.get_object(move, "PawnOwner");
    if (!p || !w.get_bool(p, "bUncontrolledSlide")) return;
    const Vec3 vel = w.get_vec(p, "Velocity");
    const float old_speed = float(std::sqrt((double(vel.y) * double(vel.y) +
                                             double(vel.z) * double(vel.z)) +
                                            double(vel.x) * double(vel.x)));
    const Vec3 n = w.get_vec(p, "UncontrolledSlideNormal");
    const Vec3 side{n.y - n.z * 0.f, n.z * 0.f - n.x, n.x * 0.f - n.y * 0.f};
    const uint8_t hint = w.get_byte(p, "MoveActionHint");
    Vec3 steering{};
    if (hint == 1) {
        steering = side;
    } else if (hint == 2) {
        steering = {-0.f - side.x, -0.f - side.y, -0.f - side.z};
    } else {
        Object* ctrl = w.get_object(p, "Controller");
        if (ctrl && apt::is_a(ctrl, "TdPlayerController")) {
            const float x = -0.f - w.get_float(ctrl, "ActualAccelX");
            const float s = (x == 0.f) ? 0.f : float(double(x) / std::fabs(double(x)));
            steering = {side.x * s, side.y * s, side.z * s};
        }
    }
    const float step = w.get_float(move, "SideControl") * dt;
    const Vec3 v2{vel.x + steering.x * step, vel.y + steering.y * step, vel.z + steering.z * step};
    const float max_slide = w.get_float(move, "MaxSlideSpeed");
    const float speed = (max_slide >= old_speed) ? old_speed : max_slide;
    const Vec3 dir = pc_safe_normal(v2, /*zyx_order=*/true);
    p = w.get_object(move, "PawnOwner");
    if (p) {
        w.set_vec(p, "Velocity", {dir.x * speed, dir.y * speed, dir.z * speed});
        if (!w.get_bool(move, "bTouchedFallHeightVolume"))
            w.set_float(p, "EnterFallingHeight", w.get_vec(p, "Location").z);
    }
}

// UTdMove_EnterCover::PrePerformPhysics (PC 0x011fe0d0).
void enter_cover_pre_move(World& w, Object* pawn, Object* move, float dt) {
    tick_precise(w, pawn, move, dt);
    if (w.get_bool(move, "bPerformedPhysics") && w.get_bool(move, "bCheckFailCondition")) {
        if (Object* p = w.get_object(move, "PawnOwner")) {
            const Vec3 prev = w.get_vec(move, "PreviousLocation");
            const Vec3 cur = w.get_vec(p, "Location");
            const double dx = double(prev.x) - double(cur.x);
            const double dy = double(prev.y) - double(cur.y);
            const double dist_xy = std::sqrt(dx * dx + dy * dy);
            const double thresh = double(w.get_float(move, "PreciseLocationSpeed")) * double(dt) * 0.25;
            if (thresh > dist_xy) w.event(move, "FailedToReachPreciseLocation");
        }
    }
    w.set_bool(move, "bPerformedPhysics", true);
    if (Object* p = w.get_object(move, "PawnOwner"))
        w.set_vec(move, "PreviousLocation", w.get_vec(p, "Location"));
}

// 0116E670. Pitch and yaw use different x87 multiplication orders.
Rot3 pc_rotation(Vec3 v) {
    constexpr double turn = 0.15915494309189535;
    const auto yaw = std::atan2(Extended(v.y), Extended(v.x))*65535*turn;
    const auto pitch = std::atan2(Extended(v.z), distance_xy(v, {}))*turn*65535;
    return {pc_trunc(std::nearbyint(float(pitch))), pc_trunc(std::nearbyint(float(yaw))), 0};
}

// 011FDDE0 / 011F8640. AbortMove can change both the owner and its velocity.
void slide_pre_move(World& w, Object* move, float dt) {
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!w.get_object(pawn, "Controller") || apt::property(pawn, "Health").as<int32_t>(PropKind::Int) <= 0)
        return;
    auto v = w.get_vec(pawn, "Velocity");
    const float limit = w.get_float(move, "SlideAbortSpeed");
    if (w.get_byte(pawn, "MoveActionHint") == 4 || limit*limit > dot3(v, v)) {
        w.event(move, "AbortMove");
        pawn = w.get_object(move, "PawnOwner");
        v = w.get_vec(pawn, "Velocity");
    }
    auto r = w.get_rot(pawn, "Rotation");
    const auto view = w.get_rot(w.get_object(pawn, "Controller"), "Rotation");
    int step = pc_trunc((dt*.2f)*float(signed_yaw(wrap_sub(view.yaw, r.yaw))));
    auto vr = pc_rotation(v);
    const auto hint = w.get_byte(pawn, "MoveActionHint");
    if (hint == 1 || hint == 2) step = wrap_add(step, pc_trunc(dt*(hint == 1 ? -2000.f : 2000.f)));
    vr.yaw = wrap_add(vr.yaw, step);
    r.yaw = wrap_add(r.yaw, step);
    w.set_rot(pawn, "Rotation", r);
    const float speed = float(distance_xy(v, {}));
    w.set_vec(pawn, "Velocity", times(axis(vr), speed));
    const int32_t target = wrap_sub(16384, pc_rotation(w.get_vec(pawn, "Floor")).pitch);
    if (auto* p = w.prop_of(move, "SlideAngleTarget"))
        std::memcpy(move->props+p->offset, &target, sizeof target);
    if (auto* first = apt::property(pawn, "SwingControl1p").object()) {
        // SkelControlSingleBone.BoneRotation starts at B0, roll is B8.
        auto a = w.get_rot(first, "BoneRotation");
        a.roll = wrap_add(a.roll, signed_yaw(pc_trunc(float(wrap_sub(target, a.roll))*(dt*10.f))));
        w.set_rot(first, "BoneRotation", a);
        auto* third = apt::property(pawn, "SwingControl3p").object();
        auto b = w.get_rot(third, "BoneRotation");
        b.roll = w.get_rot(first, "BoneRotation").roll;
        w.set_rot(third, "BoneRotation", b);
    }
    const bool clear = test_can_uncrouch_impl(w, move);
    w.set_bool(w.get_object(move, "PawnOwner"), "bCanUnCrouch", clear);
}

// 0116F1C0 -> 00695D40. Convert the matrix to a quaternion before
// rotating the offset, including the largest-diagonal path for trace <= 0.
Vec3 melee_offset(Rot3 r, Vec3 v) {
    float m[3][3], q[3], scalar;
    rot_axes(r.pitch & 65535, r.yaw & 65535, r.roll & 65535, m[0], m[1], m[2]);
    const float trace = (m[0][0]+m[1][1])+m[2][2];
    if (trace > 0) {
        const float inv = detmath::refined_inverse_sqrt(trace+1.f);
        scalar = (1.f/inv)*.5f;
        for (int i = 0; i < 3; ++i) {
            const int j = (i+1)%3, k = (j+1)%3;
            q[i] = (m[j][k]-m[k][j])*(inv*.5f);
        }
    } else {
        int i = m[1][1] > m[0][0] ? 1 : 0;
        if (m[2][2] > m[i][i]) i = 2;
        const int j = (i+1)%3, k = (j+1)%3;
        const float inv = detmath::refined_inverse_sqrt(((m[i][i]-m[j][j])-m[k][k])+1.f);
        q[i] = (1.f/inv)*.5f;
        scalar = (m[j][k]-m[k][j])*(inv*.5f);
        q[j] = (m[i][j]+m[j][i])*(inv*.5f);
        q[k] = (m[i][k]+m[k][i])*(inv*.5f);
    }
    const Vec3 vector{q[0],q[1],q[2]};
    const Vec3 cross{v.z*q[1]-q[2]*v.y, q[2]*v.x-v.z*q[0], v.y*q[0]-q[1]*v.x};
    return plus(plus(times(cross, scalar*2.f), times(vector, dot_zyx(v, vector)*2.f)),
                times(v, scalar*scalar-dot_zyx(vector, vector)));
}

Vec3 normalized_in_place(Vec3 v) {
    const float q = dot3(v, v);
    return q > 1.e-8f ? times(v, detmath::refined_inverse_sqrt(q)) : v;
}

Vec3 melee_direction(Vec3 delta, Vec3 forward) {
    constexpr float angle = 35.f*kRadians;
    forward = normalized_in_place(forward);
    const auto n = normalized_in_place(delta);
    if ((n.y*forward.y + forward.z*n.z) + forward.x*n.x >= angle) return delta;
    const float proj = (delta.y*forward.y + delta.z*forward.z) + delta.x*forward.x;
    const auto side = normalized_in_place(minus(delta, times(forward, proj)));
    const auto dir = normalized_in_place(plus(times(side, float(std::sin(Extended(angle)))), forward));
    const Extended x = delta.x, y = delta.y, z = delta.z;
    return times(dir, float(std::sqrt((y*y + z*z) + x*x)));
}

void melee_pre_move(World& w, Object* move) {
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* controller = w.get_object(pawn, "Controller");
    if (!controller) return;
    if (w.get_byte(w.world_info(), "NetMode") != 0) {
        if (!apt::is_a(controller, "PlayerController")) return;
        controller = w.get_object(pawn, "Controller");
        if (!apt::is_a(w.get_object(controller, "Player"), "LocalPlayer")) return;
    }
    controller = w.get_object(pawn, "Controller");
    if (!controller) return;
    if (w.get_bool(move, "bTargeting") && !w.get_object(move, "TargetPawn") &&
        apt::is_a(controller, "TdPlayerController")) {
        auto* target = me_melee_target(w, controller, w.get_float(move, "TargetingMaxDistance"));
        w.set_object(move, "TargetPawn", target);
    }
    if (!w.get_bool(move, "bHitDetection")) return;
    pawn = w.get_object(move, "PawnOwner");
    const auto offset = melee_offset(w.get_rot(pawn, "Rotation"), w.get_vec(move, "TraceOffset"));
    auto* mesh = apt::property(pawn, "Mesh1p").object();
    const auto name = w.get_name(move, "HitDetectionBone");
    Vec3 bone{};
    if (mesh && !name.none()) {
        if (auto* tree = animtree_runtime(w, mesh))
            if (!tree->bone_transform(name, 0, &bone, nullptr)) bone = {};
    }
    const auto start = plus(offset, bone);
    w.set_vec(move, "HitDetectionStart", start);
    const auto delta = minus(start, w.get_vec(move, "HitDetectionLastStart"));
    const auto dir = normalized_in_place(melee_direction(delta, axis(w.get_rot(pawn, "Rotation"))));
    const auto end = plus(start, times(dir, 10.f));
    // SingleLineCheck(TRACE_Pawns | TRACE_SingleResult), without the
    // MovementTrace forced bCollideWorld bit or a selected-victim filter.
    ActorLineTrace policy{pawn, ActorTraceTargets::Pawns};
    policy.flags = 0x401;
    auto query = policy.geometry_query();
    const auto extent = w.get_vec(move, "TraceExtent");
    SweepHit hit{}, actor{};
    bool blocked = collision_world() && collision_world()->line_trace(
        start, end, extent, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
    if (actor_trace(w, pawn, start, end, extent, false, &actor, &policy) &&
        (!blocked || actor.time < hit.time)) {
        hit = actor;
        blocked = true;
    }
    if (blocked) w.event_parms(move, "TriggerDamage", [&](Function* fn, uint8_t* args) {
        auto* victim = apt::is_a(hit.actor, "TdPawn") ? hit.actor : nullptr;
        for (const Property* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object) std::memcpy(args + p->offset, &victim, sizeof victim);
    });
    w.set_vec(move, "HitDetectionLastStart", w.get_vec(move, "HitDetectionStart"));
}

// Dispatch UTdMove::PrePerformPhysics (+0x118) by PC vtable class hierarchy.
// 012073C0 and 012071F0 prepare acceleration. Only startNewPhysics moves the pawn.
void wall_pre_move(World& w, Object* pawn, Object* move, float dt, bool climb) {
    w.set_float(move, "FrictionModifier", 0.f);
    physics_pre_move(w, pawn, move, dt);
    if (w.get_byte(pawn, "Physics") == PHYS_Falling) {
        set_move(w, pawn, 2);
        return;
    }
    if (climb) {
        if (!w.get_bool(move, "bFoundPossibleHandPlant") && possible_hand_plant(w, pawn, move))
            w.event(move, "FoundPossibleHandPlant");
        try_double_jump(w, move);
        if (w.get_bool(move, "bHasReachedWall")) {
            const auto v = w.get_vec(pawn, "Velocity"), n = w.get_vec(pawn, "Floor");
            w.set_vec(pawn, "Velocity", minus(v, times(n, (v.z*n.z+v.x*n.x)+n.y*v.y)));
            w.set_float(move, "FrictionModifier", w.get_float(move, "WallClimbingVerticalFriction"));
        }
        w.set_vec(pawn, "Acceleration", {0, 0, -0.f-w.get_float(move, "WallClimbingGravity")});
        return;
    }
    auto fall = [&] {
        w.event(pawn, "FallingOffWall");
        if (w.get_byte(pawn, "Physics") == PHYS_WallRunning) actor_set_physics(w, pawn, PHYS_Falling);
    };
    if (.1f > w.get_float(pawn, "VelocityMagnitude")) fall();
    const auto state = w.get_byte(pawn, "MovementState");
    if (!w.get_bool(move, "bChangedConstraints") && w.get_float(move, "MoveActiveTime") > .3f) {
        const int yaw = signed_yaw(pc_rotation(w.get_vec(move, "WallNormal")).yaw);
        if (state == 4) SpeedSamples::integer(w, move, "MaxContraintWorld") = yaw+20000;
        if (state == 5) SpeedSamples::integer(w, move, "MinContraintWorld") = yaw-20000;
        w.set_bool(move, "bChangedConstraints", true);
    }
    auto v = w.get_vec(pawn, "Velocity");
    if (w.get_bool(move, "bHasReachedWall")) {
        const float speed = float(distance_xy(v, {}));
        const auto n = w.get_vec(pawn, "Floor");
        const auto tangent = pc_flat_normal({n.y - n.z*0.f, n.z*0.f - n.x, n.x*0.f - n.y*0.f});
        const float sign = state == 5 ? 1.f : -1.f;
        w.set_vec(pawn, "Velocity", {sign*(tangent.x*speed), sign*(tangent.y*speed), v.z});
        w.set_float(move, "FrictionModifier", w.get_float(move, "WallRunningHorisontalFriction"));
    }
    if (w.get_bool(move, "bStartMovingIntoWall")) return;
    if (w.get_float(move, "WallRunningVelocityStopLimit") > v.z) return fall();
    w.set_vec(pawn, "Acceleration", {0, 0, -0.f-w.get_float(move, v.z > 0 ?
        "WallRunningHorisontalAcceleration" : "WallRunningHorisontalDeceleration")});
}

void pre_physics_move(World& w, Object* pawn, Object* move, float dt) {
    if (apt::is_a(move, "TdMove_WallRun")) return wall_pre_move(w, pawn, move, dt, false);
    if (apt::is_a(move, "TdMove_WallClimb")) return wall_pre_move(w, pawn, move, dt, true);
    if (apt::is_a(move, "TdMove_Slide")) {
        tick_precise(w, pawn, move, dt);
        slide_pre_move(w, move, dt);
        return;
    }
    if (apt::is_a(move, "TdMove_MeleeBase")) {
        physics_pre_move(w, pawn, move, dt);
        melee_pre_move(w, move);
        return;
    }
    if (apt::is_a(move, "TdMove_Grab")) {
        physics_pre_move(w, pawn, move, dt);
        advance_shimmy(w, w.get_object(move, "PawnOwner"), move, dt);
        return;
    }
    if (apt::is_a(move, "TdMove_Crouch")) {
        // UTdMove_Crouch::PrePerformPhysics (0x011fe160): no parent pre call.
        w.set_bool(pawn, "bCanUnCrouch", test_can_uncrouch_impl(w, move));
        return;
    }
    if (apt::is_a(move, "TdMove_EnterCover")) {
        enter_cover_pre_move(w, pawn, move, dt);
        return;
    }
    if (apt::is_a(move, "TdMove_Falling")) {
        // UTdMove_Falling::PrePerformPhysics (0x012077b0).
        physics_pre_move(w, pawn, move, dt);
        const float air = dt + w.get_float(move, "AirTime");
        w.set_float(move, "AirTime", air);
        w.set_bool(move, "bStickyAim", air > w.get_float(move, "StickyAimAfterAirTime"));
        return;
    }
    if (apt::is_a(move, "TdMove_AirBarge")) {
        airbarge_pre_move(w, pawn, move, dt);
        return;
    }
    if (apt::is_a(move, "TdMove_Barge")) {
        // UTdMove_Barge::PrePerformPhysics (0x012090d0).
        physics_pre_move(w, pawn, move, dt);
        barge_abort_check(w, move);
        return;
    }
    if (apt::is_a(move, "TdMove_180TurnInAir")) {
        // UTdMove_180TurnInAir::PrePerformPhysics (0x0120c120).
        physics_pre_move(w, pawn, move, dt);
        Object* p = w.get_object(move, "PawnOwner");
        if (p && (w.get_float(move, "MoveActiveTime") > 0.3f) &&
            (0.1f > w.get_float(p, "VelocityMagnitude")))
            set_move(w, p, 20);
        return;
    }
    if (apt::is_a(move, "TdMove_RumpSlide")) {
        rumpslide_pre_move(w, pawn, move, dt);
        return;
    }
    if (apt::is_a(move, "TdPhysicsMove")) {
        physics_pre_move(w, pawn, move, dt);
        return;
    }
    tick_precise(w, pawn, move, dt);
}

void tick_move(World& w, Object* pawn, float dt) {
    if (!w.get_byte(pawn, "MovementState")) return;
    auto* move = active_move(w, pawn);
    if (!move) return;
    auto* owner = w.get_object(move, "PawnOwner");
    if (apt::is_a(move, "TdMove_IntoGrab")) adjust_grab(w, owner, move);
    else if (apt::is_a(move, "TdPhysicsMove")) check_auto_moves(w, owner, move);

    // 012B2D7B reloads the array and state after +124.
    const auto state = w.get_byte(pawn, "MovementState");
    auto* current = move_at(w, pawn, state);
    if (!current) return;
    // The traversal overrides also belong to +118, after the +124 reload. The swing and the ladder call
    // the tick of the class above at their end, the beam and the ledge walk at their start, the zip line never.
    if (state == 60) me_advance_swing(w, pawn, actor_shape(w, pawn), current, dt);
    if (state == 21) me_tick_climb(w, pawn, current, dt);
    if (state != 28) pre_physics_move(w, w.get_object(current, "PawnOwner"), current, dt);
    if (!w.is_live(pawn)) return;
    advance_traversal(w, pawn, current, state, dt);
    if (!w.is_live(pawn) || state != w.get_byte(pawn, "MovementState")) return;
    if (state == 61) me_advance_coil(w, pawn, current, dt);
}

void tick_precise_rotation(World& w, Object* pawn, Object* move, float dt) {
    if (!w.get_bool(move, "bUsePreciseRotation") ||
        w.get_bool(move, "bReachedPreciseRotation")) return;

    // 0x011fdaa0: shorten to the signed 16-bit arc, truncate each step
    // towards zero and snap on the last frame. Rotation only, not pitch.
    const float left = w.get_float(move, "PreciseRotationInterpolationTime");
    const int target = w.get_rot(move, "PreciseRotation").yaw;
    auto rot = w.get_rot(pawn, "Rotation");
    const bool done = !(left > dt);
    const int step = done ? 0 : pc_trunc(float(signed_yaw(wrap_sub(target, rot.yaw))) * (dt/left));
    rot.yaw = done ? target : signed_yaw(wrap_add(rot.yaw, step));
    if (done) w.set_bool(move, "bReachedPreciseRotation", true);
    auto* pc = w.get_object(pawn, "Controller");
    if (pc && !w.get_bool(move, "bDisableControllerFacingPawnYawRotation")) {
        auto view = w.get_rot(pc, "Rotation");
        view.yaw = done ? target : signed_yaw(wrap_add(view.yaw, step));
        w.set_rot(pc, "Rotation", view);
    }
    if (!done) w.set_float(move, "PreciseRotationInterpolationTime", left-dt);
    move_actor_delta(w, pawn, {}, &rot);
    pawn = w.get_object(move, "PawnOwner");
    auto desired = w.get_rot(pawn, "DesiredRotation");
    desired.yaw = w.get_rot(pawn, "Rotation").yaw;
    w.set_rot(pawn, "DesiredRotation", desired);
}

// PC 0x011fdc7e..ddba clears each pair of flags before dispatch. A script
// may set a new goal, stop, or leave flying physics during its callback.
void precise_callbacks(World& w, Object* move) {
    bool ready = false;
    auto reached = [&](const char* use, const char* done, const char* event,
                       const char* other_use, const char* other_done) {
        if (!w.get_bool(move, done)) return;
        w.set_bool(move, use, false);
        w.set_bool(move, done, false);
        w.event(move, event);
        if (w.get_bool(move, other_use) && !w.get_bool(move, other_done)) {
            w.set_bool(move, "bDelayRotationAndLocationCallback", true);
        } else {
            ready = true;
            if (!w.get_bool(move, "bDelayRotationAndLocationCallback"))
                w.event(move, "ReachedPreciseLocationAndRotation");
        }
    };
    reached("bUsePreciseLocation", "bReachedPreciseLocation", "ReachedPreciseLocation",
            "bUsePreciseRotation", "bReachedPreciseRotation");
    reached("bUsePreciseRotation", "bReachedPreciseRotation", "ReachedPreciseRotation",
            "bUsePreciseLocation", "bReachedPreciseLocation");
    if (ready && w.get_bool(move, "bDelayRotationAndLocationCallback")) {
        w.set_bool(move, "bDelayRotationAndLocationCallback", false);
        w.set_bool(move, "bUsePreciseLocation", false);
        w.set_bool(move, "bReachedPreciseLocation", false);
        w.set_bool(move, "bUsePreciseRotation", false);
        w.set_bool(move, "bReachedPreciseRotation", false);
        w.event(move, "ReachedPreciseLocationAndRotation");
    }
}

void tick_precise(World& w, Object* pawn, Object* move, float dt) {
    if (w.get_bool(move, "bUsePreciseLocation") && !w.get_bool(move, "bReachedPreciseLocation"))
        aim_precise(w, pawn, move, dt);
    tick_precise_rotation(w, w.get_object(move, "PawnOwner"), move, dt);
    precise_callbacks(w, move);
}

// PC 0x012050f0 -> 0x011f4160. Sweep the tall search box, then probe
// down behind the wall. The returned XY is on the lip, not the inset ray.
void find_ledge_in_front(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 temp[3]{};
    auto* location = vm.get_ref(f, reinterpret_cast<uint8_t*>(&temp[0]));
    auto* ledge_normal = vm.get_ref(f, reinterpret_cast<uint8_t*>(&temp[1]));
    auto* move_normal = vm.get_ref(f, reinterpret_cast<uint8_t*>(&temp[2]));
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) vm.fail(&f, "ledge search needs pawn and collision");
    auto start = w.get_vec(pawn, "Location");
    const auto extent = w.get_vec(pawn, "LedgeFindExtent");
    const float distance = w.get_float(pawn, "LedgeFindDistance");
    const auto yaw = w.get_rot(pawn, "Rotation").yaw;
    const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    const Vec3 end{start.x + distance * x, start.y + distance * y, start.z};
    Lip lip{};
    const uint32_t found = query_ledge(w, pawn, start, end, extent, false, lip);
    if (found) {
        std::memcpy(location, &lip.edge, sizeof(Vec3));
        std::memcpy(ledge_normal, &lip.up, sizeof(Vec3));
        std::memcpy(move_normal, &lip.normal, sizeof(Vec3));
        w.set_object(pawn, "MovementActor", lip.actor);
        // The moves ask these three next. Without them they answer for the ledge of the search before.
        w.set_object(pawn, "MovementExclusionVolume", volume_at(w, lip.edge, "TdGame.TdMovementExclusionVolume"));
        w.set_bool(pawn, "bFoundLedgeExcludesHandMoves", lip.excludes_hands);
        w.set_bool(pawn, "bFoundLedgeExcludesFootMoves", lip.excludes_feet);
    }
    if (result) std::memcpy(result, &found, sizeof found);
}
}  // namespace

// BasePre supplies the aimed velocity and clears acceleration. The walking
// CalcVelocity jump to 012B3BBB bypasses braking on this same tick.
bool me_precise_walk_velocity(World& w, Object* pawn, Vec3& velocity, Vec3 acc, float speed, float dt) {
    auto* move = active_move(w, pawn);
    if (!move || !w.get_bool(move, "bUsePreciseLocation") ||
        w.get_bool(w.get_object(pawn, "Controller"), "bPreciseDestination")) return false;
    auto* mesh = w.get_object(pawn, "Mesh");
    if (!w.get_bool(pawn, "bForceRegularVelocity") &&
        (w.get_bool(pawn, "bForceRMVelocity") || (mesh && w.get_byte(mesh, "RootMotionMode") != 2))) return false;
    velocity = plus(velocity, times(acc, dt));
    const float limit = float(speed * me_move_speed_scale(w, pawn, move));
    if (dot3(velocity, velocity) > limit*limit)
        velocity = times(pc_safe_normal(velocity, false), limit);
    return true;
}

// ATdPawn::TickSpecial (0x012bed4d) runs on the live pawn even when
// movement input is locked. Offsets introduced by a change of support
// recover in each mesh's local axes, not along the velocity vector.
static void me_tick_mesh_translation(World& w, Object* pawn, float dt) {
    const float target = w.get_float(pawn, "TargetMeshTranslationZ");
    float step = 100.f * dt;
    const auto state = w.get_byte(pawn, "MovementState");
    if (state == 1 || state == 15) {
        const auto v = w.get_vec(pawn, "Velocity");
        step *= std::min(1.f, float(detmath::sqrt(double(v.x)*v.x + double(v.y)*v.y) * .01f));  // 012BA308, on the x87
    }
    for (const auto* key : {"Mesh1p", "Mesh3p"}) {
        auto* mesh = component(w, pawn, key);
        if (!mesh) continue;
        auto t = w.get_vec(mesh, "Translation");
        const float dz = target - t.z;
        if (std::abs(t.x) <= .0001f && std::abs(t.y) <= .0001f && std::abs(dz) <= .0001f) continue;
        if (std::abs(t.x) > .0001f) t.x -= std::clamp(t.x, -step, step);
        if (std::abs(t.y) > .0001f) t.y -= std::clamp(t.y, -step, step);
        if (std::abs(dz) > .0001f) {
            const float vertical = std::max(1.f, std::abs(dz) * dt * 10.f);
            t.z += std::clamp(dz, -vertical, vertical);
        }
        w.set_vec(mesh, "Translation", t);
    }
}

namespace {
// What the moves of the pursuit cop add to the tick of the class above. Only he owns them.

// UTdMove_BotJump 0x011f7a50 and UTdMove_JumpBot_Base 0x011f7bc0: the floor under the node of the route.
Vec3 bot_landing_place(World& w, Object* move) {
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn) return {};
    auto* bot = w.get_object(pawn, "myController");
    auto* node = bot ? w.get_object(bot, "MoveTarget") : nullptr;
    const auto place = w.get_vec(node ? node : pawn, "Location");
    if (!node) return place;
    auto* body = w.get_object(pawn, "CylinderComponent");
    const float radius = w.get_float(body, "CollisionRadius");
    SweepHit hit;
    if (!pc_local_trace(w, pawn, hit, {place.x, place.y, place.z - 200.f}, place, {radius, radius, 1.f}, 0x24df)) return place;
    return {hit.location.x, hit.location.y, w.get_float(body, "CollisionHeight") + hit.location.z};
}
void landing_place_native(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    const auto place = bot_landing_place(*vm.world, self);
    if (result) std::memcpy(result, &place, sizeof place);
}

// UTdMove_BotLanding 0x012406f0: how far the route goes on in the way that he runs, up to a node with another move.
float landing_stretch(World& w, Object* move) {
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* bot = pawn ? w.get_object(pawn, "Controller") : nullptr;
    const auto way = pawn ? w.get_vec(pawn, "VelocityDir2D") : Vec3{};
    float stretch = float(std::sqrt(Extended(way.x)*way.x + Extended(way.y)*way.y));
    if (!bot || !apt::is_a(bot, "TdAIController")) return stretch;
    const auto from = w.get_vec(pawn, "Location");
    const auto route = apt::property(bot, "RouteCache");
    for (int i = 1, count = route.array().num; i < count; ++i) {
        auto* node = route.element(i).object();
        if (!node) break;
        const auto place = w.get_vec(node, "Location");
        float x = place.x - from.x, y = place.y - from.y, z = 0.f;
        const float square = y*y + x*x;
        const float distance = detmath::sqrt(square);
        if (square > 1.e-8f) {
            const float inverse = detmath::refined_inverse_sqrt(square);
            x *= inverse, y *= inverse, z *= inverse;
        }
        if (.8f > (y*way.y + z*way.z) + x*way.x) break;
        if (w.get_bool(node, "bIsSpecialMove")) {
            auto* next = i + 1 < count ? route.element(i + 1).object() : nullptr;
            auto* link = path::reach_spec(node, next);
            // After the last node the PC asks for a link to nothing. One into a level that is not there has no end.
            const auto links = apt::property(node, "PathList");
            for (int k = 0; !next && !link && k < links.array().num; ++k) {
                auto* held = links.element(k).object();
                if (held && !path::endpoint(held)) link = held;
            }
            if (!link || !apt::is_a(link, "TdReachSpec_Jump") || w.get_bool(link, "MustJump")) return distance - 50.f;
        }
        stretch = distance;
    }
    return stretch;
}
void landing_stretch_native(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    const float stretch = landing_stretch(*vm.world, self);
    if (result) std::memcpy(result, &stretch, sizeof stretch);
}

// UTdMove_JumpIntoGrabBot 0x0120c060, before the tick of the class above.
void tick_jump_into_grab(World& w, Object* pawn, Object* move) {
    const auto to = w.get_vec(move, "PreciseLocation"), at = w.get_vec(pawn, "Location"), v = w.get_vec(pawn, "Velocity");
    const Extended x = to.x - at.x, y = to.y - at.y;
    if (.15f > std::sqrt(y*y + x*x) / std::sqrt(Extended(v.x)*v.x + Extended(v.y)*v.y)) w.event(move, "PrepareForGrab");
}

// The clip decides how far he is on his way up, for the wall run 0x0120bc00 and for the heave 0x0120bd80.
void tick_clip_climb(World& w, Object* pawn, Object* move, bool sweeps) {
    if (!w.get_bool(move, "bUsePreciseLocation") && !w.get_bool(pawn, "bIsUsingRootMotion")) {
        w.set_vec(pawn, "Velocity", {});
        w.set_vec(pawn, "Acceleration", {});
    }
    if (!w.get_bool(move, "bControlPawnMovement")) return;
    const float start = w.get_float(move, "StartTime");
    const float part = (w.get_float(w.get_object(pawn, "WorldInfo"), "TimeSeconds") - start) / (w.get_float(move, "EndTime") - start);
    const float across = w.get_float(move, "HorizontalTranslation"), up = w.get_float(move, "VerticalTranslation");
    const auto way = w.get_vec(move, "PawnRotation"), from = w.get_vec(move, "PawnLocation");
    const Vec3 to{from.x + way.x*across*part, from.y + way.y*across*part, from.z + up*part};
    if (sweeps) move_actor_delta(w, pawn, minus(to, w.get_vec(pawn, "Location")));
    else actor_checked_far_move(w, pawn, to);
}

// UTdMove_SlideBot::vf_12C (0x011f8930).
bool bot_slide_ends(World& w, Object* pawn, Object* move) {
    const auto d = minus(w.get_vec(move, "startPos"), w.get_vec(pawn, "Location")), v = w.get_vec(pawn, "Velocity");
    const float travel = w.get_float(move, "DistanceToTravel");
    return (d.z*d.z + d.y*d.y) + d.x*d.x >= travel*travel || 2500.f > (v.x*v.x + v.y*v.y) + v.z*v.z;
}

// UTdMove_BotPursuitGetDistance 0x011f8ac0. It does not call the tick of the class above.
void tick_get_distance(World& w, Object* pawn, Object* move) {
    auto* info = w.get_object(pawn, "WorldInfo");
    auto* game = w.get_object(info, "Game");
    if (game && w.get_float(info, "TimeDilation") == w.get_float(game, "PauseGameSpeed")) return;
    float part = w.get_float(move, "MoveActiveTime") * 3.33333325f;
    if (part >= 1.f) part = 1.f;
    const auto turned = [&](const char* start, const char* turn) {
        return pc_trunc(float(SpeedSamples::integer(w, move, turn))*part + float(SpeedSamples::integer(w, move, start)));
    };
    auto facing = w.get_rot(pawn, "Rotation");
    facing.yaw = turned("InitialPawnRotationYaw", "DeltaPawnRotationYaw");
    w.set_rot(pawn, "Rotation", facing);
    SpeedSamples::integer(w, pawn, "LegRotation") = turned("InitialLegRotationYaw", "DeltaLegRotationYaw");
}

// UTdMove_BotJump 0x01207970 and UTdMove_JumpBot_Base 0x012079f0: the clip of the landing starts in time.
void tick_bot_jump(World& w, Object* pawn, Object* move, bool asks) {
    if (w.get_bool(move, "bAnticipating") || (asks && !w.get_bool(move, "bDoAnticipation"))) return;
    const float down = w.get_vec(pawn, "Velocity").z;
    if (down >= 0.f) return;
    const float left = (-1.f / down) * (w.get_vec(pawn, "Location").z - w.get_vec(move, "PreciseLocation").z);
    if (w.get_float(move, "AnticipationTime") >= left) w.event(move, "StartAnticipation");
}

// After the tick of the class above.
void tick_pursuit_move(World& w, Object* pawn, Object* move) {
    if (apt::is_a(move, "TdMove_JumpBot_Base")) tick_bot_jump(w, pawn, move, false);
    else if (apt::is_a(move, "TdMove_BotJump")) tick_bot_jump(w, pawn, move, true);
    else if (apt::is_a(move, "TdMove_WallRunBot")) tick_clip_climb(w, pawn, move, false);
    else if (apt::is_a(move, "TdMove_StandGrabHeaveBot")) tick_clip_climb(w, pawn, move, true);
    else if (apt::is_a(move, "TdMove_SlideBot") && bot_slide_ends(w, pawn, move)) w.event(move, "AbortSlide");
}
}  // namespace

// AController::MoveToward (0x00fa37c0) calls slot 0x11c of the link that a guard starts. A link with a move prepares the move
// and tells the script; every other link ends a slide.
namespace {
struct Link {
    World& w;
    Object *bot, *pawn, *spec, *node, *goal;

    Object* move(int index) const { return apt::property(pawn, "Moves").element(index).object(); }
    void set_move_stop(Object* to) const { w.set_bool(to, "bStopAfterMove", w.get_bool(node, "bStopAfterMove")); }
    void free_hands() const {
        if (w.get_byte(w.get_object(pawn, "MyWeapon"), "WeaponType") == 1) w.event(pawn, "SwitchHeavyLightWeapon");
    }
    void precise(Object* to, Vec3 place, uint8_t mode, float speed, Vec3 way, float seconds) const {
        w.event_parms(to, "SetPreciseLocation", [&](Function* fn, uint8_t* args) {
            std::memcpy(args + fn->find_prop(names().make("PreciseLocationToReach"))->offset, &place, sizeof place);
            args[fn->find_prop(names().make("InterpMode"))->offset] = mode;
            std::memcpy(args + fn->find_prop(names().make("PreciseLocationSpeedToUse"))->offset, &speed, sizeof speed);
        });
        const float v[3]{way.x, way.y, way.z};
        int32_t rot[3];
        vector_to_rot(v, rot);
        w.event_parms(to, "SetPreciseRotation", [&](Function* fn, uint8_t* args) {
            std::memcpy(args + fn->find_prop(names().make("PreciseRotationToReach"))->offset, rot, sizeof rot);
            std::memcpy(args + fn->find_prop(names().make("PreciseRotationTimeToUse"))->offset, &seconds, sizeof seconds);
        });
    }
    // The wall in front of him, from where he stands: 1200 units along the flat direction of the link.
    bool wall(Vec3 from, Vec3 to, SweepHit& hit, Vec3& inward) const {
        const auto at = w.get_vec(pawn, "Location");
        if (!collision_world() || !movement_hit(w, pawn, at, plus(at, times(pc_flat_normal(minus(to, from)), 1200.f)), {}, 0x2486, hit)) return false;
        inward = times(hit.normal, -1.f);
        return true;
    }

    // UTdReachSpec_Jump 0x01243d00.
    void jump() const {
        const auto from = w.get_vec(pawn, "Location"), to = w.get_vec(goal, "Location");
        const Extended x = Extended(to.x) - from.x, y = Extended(to.y) - from.y;
        const float span = float(std::sqrt(y*y + x*x)), drop = float(std::fabs(Extended(from.z) - to.z));
        const bool near = w.get_float(node, "MaxShortJump") >= span, medium = near || w.get_float(node, "MaxMediumJump") >= span;
        const bool low = near && drop <= 10.f;
        auto* landing = move(20);
        w.set_byte(landing, "JumpLength", medium ? 1 : 2);
        const bool must = w.get_bool(spec, "MustJump");
        w.set_bool(bot, "bCheckForLedges", must);
        if (must) {
            auto* leap = move(low ? 64 : medium ? 65 : 66);
            w.set_bool(leap, "bDoAnticipation", true);
            w.set_float(leap, "ForcedSpeed", w.get_float(node, "ForcedSpeed"));
        }
        set_move_stop(landing);
        if (!must) return;
        free_hands();
        w.event(bot, low ? "TdShortJump" : medium ? "TdMediumJump" : "TdLongJump");
    }

    // UTdReachSpec_Vault 0x012442a0.
    void vault() const {
        free_hands();
        auto* over = move(9);
        for (auto* flag : {"bHighVault", "bVaultOnto"}) w.set_bool(over, flag, w.get_bool(spec, flag));
        w.set_vec(over, "EndLocation", w.get_vec(spec, "LandingLocation"));
        w.set_vec(over, "HandLocation", w.get_vec(spec, "HandPlantLocation"));
        auto start = w.get_vec(node, "Location");
        start.z -= w.get_float(w.get_object(node, "CylinderComponent"), "CollisionHeight");
        w.set_vec(over, "StartLocation", start);
        set_move_stop(over);
        w.event(bot, "TdVaultOver");
    }

    // UTdReachSpec_GrabHeave 0x01244460: he jumps from the ground to the edge of a wall and pulls himself up.
    void grab_heave() const {
        free_hands();
        auto *reach = move(68), *pull = move(10);
        const auto hand = w.get_vec(spec, "HandPlantLocation"), start = w.get_vec(spec, "StartLocation"), end = w.get_vec(spec, "EndLocation");
        w.set_vec(reach, "GrabLocation", hand);
        w.set_vec(reach, "StartLocation", start);
        w.set_vec(reach, "EndLocation", hand);
        set_move_stop(pull);
        const auto way = pc_flat_normal(minus(end, start));
        const float up = end.z - start.z, wall = w.get_float(reach, "WallDistance"), top = wall + 71.5f;
        const auto at = plus(start, times(way, wall));
        w.set_vec(pull, "MoveStartLocation", {at.x, at.y, at.z + (up - 186.f)});
        w.set_vec(pull, "MoveIntermediateLocation", {at.x, at.y, at.z + up});
        const auto over = plus(start, times(way, top));
        w.set_vec(pull, "MoveEndLocation", {over.x, over.y, over.z + up});
        w.event(bot, "TdGrabHeave");
    }

    // UTdReachSpec_JumpIntoGrab 0x012459c0: he jumps over a gap, takes the edge of the wall and pulls himself up.
    void jump_into_grab() const {
        const auto start = w.get_vec(spec, "StartLocation"), end = w.get_vec(spec, "EndLocation");
        SweepHit hit{};
        Vec3 inward;
        if (!wall(start, end, hit, inward)) return;
        float speed = w.get_float(pawn, "VelocityMagnitude2D");
        if (w.get_bool(node, "bForceSpeed")) {
            const float wanted = w.get_float(node, "InitialSpeed"), over = speed - wanted;
            speed = std::fabs(over) < 200.f ? wanted : over < 0 ? speed + 200.f : speed - 200.f;
        }
        auto *leap = move(67), *pull = move(10);
        const auto box = actor_shape(w, pawn).half_extent;
        w.set_vec(leap, "MoveStartLocation", start);
        const Vec3 hang{hit.location.x - box.x*inward.x, hit.location.y - inward.y*box.x, end.z - 192.f - inward.z*box.x};
        w.set_vec(leap, "MoveEndLocation", hang);
        precise(leap, {hang.x, hang.y, hang.z + box.z}, 3, speed, inward, .1f);
        w.set_vec(pull, "MoveStartLocation", hang);
        const Vec3 edge{hang.x, hang.y, hang.z + 192.f};
        w.set_vec(pull, "MoveIntermediateLocation", edge);
        w.set_vec(pull, "MoveEndLocation", plus(edge, times(inward, 71.5f)));
        set_move_stop(pull);
        set_move(w, pawn, 67);
    }

    // UTdReachSpec_Wallrun 0x01244d80. The run ends where the pull-up starts.
    void wall_run() const {
        const auto start = w.get_vec(node, "StartLocation"), end = w.get_vec(node, "EndLocation");
        SweepHit hit{};
        Vec3 inward;
        if (!wall(start, end, hit, inward)) return;
        auto *run = move(40), *pull = move(10);
        const auto from = minus(hit.location, times(inward, actor_shape(w, pawn).half_extent.x + 158.f));
        const auto at = w.get_vec(pawn, "Location");
        const float dx = at.x - from.x, dy = at.y - from.y, speed = w.get_float(pawn, "VelocityMagnitude2D");
        precise(run, from, 1, -1.f, inward, speed > 0 ? float(std::sqrt(Extended(dy)*dy + Extended(dx)*dx) / speed) : 0.f);
        const Vec3 foot{from.x, from.y, start.z};
        const float height = float(std::fabs(Extended(end.z) - start.z)), low = float(std::fabs(Extended(end.z) - start.z) - 192);
        w.set_vec(run, "MoveStartLocation", plus(times(inward, 108.f), foot));
        const auto face = plus(times(inward, 158.f), foot), top = plus(times(inward, 229.5f), foot);
        const Vec3 seam{face.x, face.y, face.z + low};
        w.set_vec(run, "MoveEndLocation", seam);
        set_move_stop(pull);
        w.set_vec(pull, "MoveStartLocation", seam);
        w.set_vec(pull, "MoveIntermediateLocation", {face.x, face.y, face.z + height});
        w.set_vec(pull, "MoveEndLocation", {top.x, top.y, top.z + height});
        w.set_float(bot, "MoveTimer", w.get_float(bot, "MoveTimer") + 2.f);
        set_move(w, pawn, 40);
        walk();
    }

    // UTdReachSpec_Slide 0x01244020.
    void slide() const {
        const auto to = w.get_vec(goal, "Location");
        w.event_parms(bot, "Slide", [&](Function* fn, uint8_t* args) {
            std::memcpy(args + fn->find_prop(names().make("EndTarget"))->offset, &to, sizeof to);
        });
    }

    // UTdReachSpec 0x0123d620.
    void walk() const {
        w.set_bool(bot, "bCheckForLedges", true);
        if (w.get_bool(bot, "bSliding")) w.event(bot, "StopSlide");
    }
};
}  // namespace

void me_prepare_bot_path(World& w, Object* bot, Object* pawn, Object* spec, Object* goal) {
    if (!goal || !apt::is_a(bot, "TdAIController")) return;
    const Link link{w, bot, pawn, spec, w.get_object(spec, "Start"), goal};
    static constexpr struct {
        const char *spec, *node;
        void (Link::*start)() const;
    } moves[]{{"TdReachSpec_Jump", "TdJumpNode", &Link::jump}, {"TdReachSpec_Vault", "TdMoveNode_Vault", &Link::vault},
              {"TdReachSpec_GrabHeave", "TdMoveNode_GrabHeave", &Link::grab_heave}, {"TdReachSpec_JumpIntoGrab", "TdMoveNode_JumpIntoGrab", &Link::jump_into_grab},
              {"TdReachSpec_Wallrun", "TdMoveNode_WallRun", &Link::wall_run}, {"TdReachSpec_Slide", "TdMoveNode_Slide", &Link::slide}};
    if (apt::is_a(spec, "TdMoveReachSpec"))
        for (const auto& m : moves)
            if (apt::is_a(spec, m.spec) && apt::is_a(link.node, m.node)) return (link.*m.start)();
    link.walk();
}

namespace {
// 011F91B0 traces at half hand height, then intersects the pawn's
// heading with the offset wall plane. Guard a parallel heading.
void bot_vault_location(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    const auto start = w.get_vec(move, "StartLocation");
    const auto hand = w.get_vec(move, "HandLocation");
    const auto diff = minus(hand, start);
    Vec3 point = plus(start, {0, 0, actor_shape(w, pawn).half_extent.z});
    const auto from = plus(start, {0, 0, diff.z * .5f});
    // 011F3480 keeps the rise and the sum wide until the root is taken.
    const double x = diff.x, y = diff.y, rise = double(hand.z) - start.z;
    const auto to = plus(from, times(pc_flat_normal(diff), float(std::sqrt((x * x + y * y) + rise * rise))));
    SweepHit hit{};
    if (collision_world() && movement_hit(w, pawn, from, to, {}, 0x2086, hit)) {
        const auto rot = w.get_rot(pawn, "Rotation");
        float forward[3];
        rot_to_vector(rot.pitch, rot.yaw, forward);
        const auto at = w.get_vec(pawn, "Location");
        // The PC keeps a point 25 units on, not the direction: it is rounded where he stands, and that decides a far place.
        const auto line = minus(plus(at, times(pc_flat_normal({forward[0], forward[1], forward[2]}), 25.f)), at);
        const float divisor = dot3(line, hit.normal);
        if (std::abs(divisor) > 1.e-6f) {
            const bool low = w.get_bool(move, "bVaultOnto") && !w.get_bool(move, "bHighVault");
            const auto plane = plus(hit.location, times(hit.normal, low ? 170.f : 250.f));
            point = plus(at, times(line, dot3(minus(plane, at), hit.normal) / divisor));
        }
    }
    if (result) std::memcpy(result, &point, sizeof point);
}

void bot_vault_rotation(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto rot = w.get_rot(w.get_object(move, "PawnOwner"), "Rotation");
    const auto d = minus(w.get_vec(move, "EndLocation"), w.get_vec(move, "StartLocation"));
    const float forward[3]{d.x, d.y, d.z};
    int32_t target[3];
    vector_to_rot(forward, target);
    rot.yaw = int16_t(target[1]);
    if (result) std::memcpy(result, &rot, sizeof rot);
}
}  // namespace

// 004250E0. Too short to have a direction: it stays as it is.
static Vec3 unit_or_same(Vec3 v) {
    const float q = (v.x*v.x + v.y*v.y) + v.z*v.z;
    return q > 1.e-8f ? times(v, detmath::refined_inverse_sqrt(q)) : v;
}

// 0120ACC0. A policeman who strikes turns his body toward her, then keeps the direction.
static void tick_bot_melee(World& w, Object* pawn, Object* move, float dt) {
    auto* enemy = w.get_object(w.get_object(pawn, "myController"), "myEnemy");
    const auto attack = apt::property(move, "AttackProperties");
    const auto number = [&](const char* field) { return attack.field(field).as<float>(PropKind::Float); };
    const float active = w.get_float(move, "MoveActiveTime"), prediction = number("PredictionTime");
    const auto body = w.get_rot(pawn, "Rotation");
    const Vec3 at = w.get_vec(pawn, "Location");
    // The PC does not expect a policeman without an enemy.
    if (enemy && prediction > 0.f) {
        float part = active / prediction;
        if (active > prediction) {
            const float over = -1.f;
            std::memcpy(const_cast<uint8_t*>(attack.field("PredictionTime").data), &over, sizeof over);
            part = 1.f;
        }
        const Vec3 now = w.get_vec(enemy, "Location");
        Vec3 later = w.get_vec(move, "PredictedEnemyLocation");
        const Vec3 a = unit_or_same(minus(now, at)), b = unit_or_same(minus(later, at));
        if (-.7f > (b.z*a.z + b.y*a.y) + b.x*a.x) {
            later = now;
            w.set_vec(move, "PredictedEnemyLocation", later);
        }
        const Vec3 start = w.get_vec(move, "EnemyStartLocation");
        const Vec3 way = minus(plus(start, times(minus(later, start), number("PredictionWeight"))), at);
        auto wanted = body;
        wanted.yaw = signed_yaw(wrap_add(body.yaw, ue_trunc(float(signed_yaw(wrap_sub(pc_yaw_of(way.x, way.y), body.yaw))) * part)));
        w.set_rot(move, "WantedRotation", wanted);
    } else if (enemy && !(prediction > 0.f) && number("RotationSpeed") > 0.f) {
        const Vec3 way = minus(w.get_vec(enemy, "Location"), at), flat = unit_or_same({way.x, way.y, 0.f});
        float facing[3];
        rot_to_vector(body.pitch, body.yaw, facing);
        // 011F89E0. The angle is in degrees, and the PC takes its cosine as radians.
        const double limit = double(number("RotationLimitAngle")) * .5;
        if ((double(facing[0])*flat.x + double(facing[1])*flat.y) + double(facing[2])*flat.z > std::cos(limit)) {
            const int left = signed_yaw(wrap_sub(pc_yaw_of(way.x, way.y), body.yaw));
            const int step = std::min(ue_trunc(dt * number("RotationSpeed") * 182.044449f), std::abs(left));
            auto wanted = body;
            wanted.yaw += left > 0 ? step : left < 0 ? -step : 0;
            w.set_rot(move, "WantedRotation", wanted);
        }
    }
    const float hit_from = number("HitDetectionStartTime");
    if (hit_from >= 0.f && active > hit_from) {
        bool hit = false;
        w.event_parms(move, "TestHit", {}, [&](Function* fn, const uint8_t* args) {
            hit = bool_get(fn->return_prop, args + fn->return_prop->offset);
        });
        if (hit) for (const char* event : {"TriggerHitPlayer", "TriggerHit", "OnAfterFirstAnimation"}) w.event(move, event);
    }
    const auto wanted = w.get_rot(move, "WantedRotation");
    w.set_rot(pawn, "Rotation", wanted);
    if (active > .3f) std::memcpy(pawn->props + w.prop_of(pawn, "LegRotation")->offset, &wanted.yaw, sizeof wanted.yaw);
}

// 01207800. Half a second before the ground, a policeman who falls prepares his landing.
static void tick_bot_fall(World& w, Object* pawn, Object* move) {
    const float speed = w.get_vec(pawn, "Velocity").z;
    if (w.get_bool(move, "bPrepareLanding") || !(speed < 0.f)) return;
    Vec3 feet = w.get_vec(pawn, "Location");
    feet.z -= w.get_float(cylinder_of(w, pawn), "CollisionHeight");
    SweepHit hit{};
    if (pc_ray(w, pawn, hit, {feet.x, feet.y, feet.z - 500.f}, feet, 0x20df) &&
        std::fabs(double(feet.z) - hit.location.z) * (-1. / double(speed)) < .5) w.event(move, "CloseToGround");
}

// APawn::performPhysics (0x00efad60) runs once in every tick after the tick of the move, whatever the move is
// (0x012b2d7b to 0x012b2e0a). In flying physics it flies the body, the other physics run in tick_pawn.
static void fly_after_move(World& w, Object* pawn, float dt) {
    if (dt > 0 && w.is_live(pawn) && w.get_byte(pawn, "Physics") == PHYS_Flying) me_fly(w, pawn, dt);
}

static void tick_bot_move(World& w, Object* pawn, float dt) {
    if (auto* move = active_move(w, pawn)) {
        if (apt::is_a(move, "TdMove_BotPursuitGetDistance")) return tick_get_distance(w, pawn, move);
        if (apt::is_a(move, "TdMove_JumpIntoGrabBot")) tick_jump_into_grab(w, pawn, move);
        // HandlePlayerUnableToMove can put the alignment leg on the
        // partner. Process both channels in the same order as the player.
        if (apt::is_a(move, "TdMove_EnterCover")) enter_cover_pre_move(w, pawn, move, dt);
        else if (w.get_byte(pawn, "MovementState") != 41 && apt::is_a(move, "TdPhysicsMove")) physics_pre_move(w, pawn, move, dt);
        else tick_precise(w, pawn, move, dt);
        tick_pursuit_move(w, pawn, move);
        if (!w.is_live(pawn) || move != active_move(w, pawn)) return;
        if (w.get_byte(pawn, "MovementState") == 45) sp01::tick_bot_turn(w, pawn, move, dt);
        else if (apt::is_a(move, "TdMove_BotMelee")) tick_bot_melee(w, pawn, move, dt);
        else if (apt::is_a(move, "TdMove_FallingBot")) tick_bot_fall(w, pawn, move);
        else me_tick_bot_gait(w, pawn, move, dt);
    }
}

void me_tick_bot_move(World& w, Object* pawn, float dt) {
    if (!(dt > 0) || !apt::is_a(pawn, "TdBotPawn")) return;
    tick_bot_move(w, pawn, dt);
    fly_after_move(w, pawn, dt);
}

namespace { void finish_balance(World& w, Object* pawn, Object* move, float dt); }

// Dispatch UTdMove::PostPerformPhysics (+0x11c) by PC vtable class hierarchy.
static void post_physics_move(World& w, Object* pawn, Object* move, float dt) {
    if (apt::is_a(move, "TdMove_Landing")) {
        // UTdMove_Landing::PostPerformPhysics (0x011f7970): updates scalar wave
        // parameter BEFORE MoveActiveTime increment, then runs post(dt).
        if (Object* mat = w.get_object(move, "SoftLandingMaterialInstance")) {
            const float x = 1.f - w.get_float(move, "MoveActiveTime");
            const float val = (x >= 0.f) ? x : 0.f;
            const Name param = names().make("FXM_SoftlandingWaves_01");
            w.event_parms(
                mat, "SetScalarParameterValue",
                [&](Function* fn, uint8_t* args) {
                    if (auto* pn = fn->find_prop(names().make("ParameterName")))
                        std::memcpy(args + pn->offset, &param, sizeof param);
                    if (auto* pv = fn->find_prop(names().make("Value")))
                        std::memcpy(args + pv->offset, &val, sizeof val);
                },
                {}, /*native_buffer=*/true);
        }
        tick_move_timer(w, move, dt, true);
        return;
    }
    if (apt::is_a(move, "TdMove_Falling")) {
        // UTdMove_Falling::PostPerformPhysics (0x011f7750): post(dt) first,
        // then 0.4s predictive 0x20df ray when horizontal speed > 10.
        tick_move_timer(w, move, dt);
        if (!w.is_live(pawn) || w.get_bool(move, "bCloseToGround")) return;
        Object* p = w.get_object(move, "PawnOwner");
        if (!p) return;
        const Vec3 vel = w.get_vec(p, "Velocity");
        const double speed2d = std::sqrt(double(vel.x) * double(vel.x) +
                                         double(vel.y) * double(vel.y));
        if (!(speed2d > 10.0)) return;
        auto* cyl = cylinder_of(w, p);
        const float h = cyl ? w.get_float(cyl, "CollisionHeight") : 0.f;
        Vec3 s = w.get_vec(p, "Location");
        s.z -= h;
        const Vec3 end{s.x + vel.x * 0.4f, s.y + vel.y * 0.4f, s.z + vel.z * 0.4f};
        SweepHit hit{};
        const bool hit_found = collision_world() && movement_hit(w, p, s, end, {}, 0x20df, hit);
        w.set_bool(move, "bCloseToGround", hit_found);
        if (hit_found) w.event(move, "CloseToGround");
        return;
    }
    if (apt::is_a(move, "TdMove_RumpSlide")) {
        // UTdMove_RumpSlide::PostPerformPhysics (0x011fa1c0): tracks TimeFalling,
        // probes 150uu down via block() if > 0.1s, then always runs post(dt).
        if (Object* p = w.get_object(move, "PawnOwner")) {
            if (w.get_bool(p, "bUncontrolledSlide")) {
                w.set_float(move, "TimeFalling", 0.f);
            } else {
                const float tf = w.get_float(move, "TimeFalling") + dt;
                w.set_float(move, "TimeFalling", tf);
            }
            if (w.get_float(move, "TimeFalling") > 0.1f) {
                const Vec3 loc = w.get_vec(p, "Location");
                const bool hit = me_movement_trace_for_blocking(w, p, {loc.x, loc.y, loc.z - 150.f}, loc, {2.f, 2.f, 2.f});
                if (hit) w.set_float(move, "TimeFalling", 0.f);
                else set_move(w, p, 2);
            }
        }
        tick_move_timer(w, move, dt);
        return;
    }
    const auto state = w.get_byte(pawn, "MovementState");
    tick_move_timer(w, move, dt);
    if (!w.is_live(pawn)) return;
    if (state == 60) me_finish_swing(w, move);
    if (state == 29) finish_balance(w, pawn, move, dt);
}

// 012BB730. The final clamp applies even when the pawn is stationary.
static void update_leg_rotation(World& w, Object* pawn, float dt) {
    auto integer = [&](const char* name) -> int32_t& {
        return SpeedSamples::integer(w, pawn, name);
    };
    float timer = w.get_float(pawn, "LegRotationSlowTimer");
    if (timer > 0) {
        timer -= pc_min(timer, dt);
        w.set_float(pawn, "LegRotationSlowTimer", timer);
    }
    auto dir = w.get_vec(pawn, "Velocity");
    dir.z = 0;
    const float speed = float(distance_xy(dir, {}));
    const auto rot = w.get_rot(pawn, "Rotation");
    const int lo = integer("GoBackLegAngleLimitMin"), hi = integer("GoBackLegAngleLimitMax");
    int leg = integer("LegRotation");
    const auto state = w.get_byte(pawn, "MovementState");
    if ((state != 42 && state != 43 && speed > 20.f) ||
        w.get_bool(active_move(w, pawn), "bUsePreciseRotation")) {
        const bool falling = w.get_byte(pawn, "Physics") == PHYS_Falling;
        if (falling) dir = axis(rot);
        dir.z = 0;
        const float q = dir.x*dir.x + dir.y*dir.y;
        if (q > 1.e-8f) dir = times(dir, detmath::refined_inverse_sqrt(q));
        const float angle = float(std::acos(std::clamp(Extended(dir.x), -1., 1.))) * (dir.y > 0 ? 1 : -1);
        int target = pc_trunc(angle*32768.f*.3183098861837907f);
        const int delta = signed_yaw(wrap_sub(target, rot.yaw)), fudge = integer("LegAngleLimitFudge");
        const bool was = w.get_bool(pawn, "bGoingForward");
        const bool forward = was ? !(delta > hi+fudge || delta < lo-fudge)
                                 : delta < hi-fudge && delta > lo+fudge;
        if (forward != was) {
            w.set_bool(pawn, "bGoingForward", forward);
            w.set_float(pawn, "LegRotationSlowTimer", timer = .4f);
        }
        if (!forward) target -= 32768;
        float gain = std::clamp(speed*.005f, .1f, 1.f)*dt;
        if (timer > 0) gain *= .4f;
        if (state == 15) gain *= .5f;
        if (falling) gain *= .25f;
        leg = signed_yaw(wrap_add(leg, pc_trunc(float(signed_yaw(wrap_sub(target, leg)))*pc_min(gain*8.f, 1.f))));
    }
    integer("LegRotation") = signed_yaw(wrap_add(rot.yaw, std::clamp(signed_yaw(wrap_sub(leg, rot.yaw)), lo, hi)));
}

void me_tick_pawn_special(World& w, Object* pawn, float dt) {
    if (w.linker().profile() != GameProfile::MirrorsEdge || !apt::is_a(pawn, "TdPawn")) return;
    if (w.get_byte(pawn, "Role") == 3 && w.get_float(pawn, "BreathTime") > 0) {
        const float left = w.get_float(pawn, "BreathTime") - dt;
        w.set_float(pawn, "BreathTime", left < .001f ? 0.f : left);
        if (left < .001f) w.event(pawn, "BreathTimer");
    }
    if (!w.get_byte(pawn, "Physics"))
        if (auto* controller = w.get_object(pawn, "Controller"))
            w.set_float(controller, "MoveTimer", w.get_float(controller, "MoveTimer") - dt);
    me_tick_mesh_translation(w, pawn, dt);
    // ATdPawn::TickSpecial, 0x012bed52. Each exclusion lasts through
    // the physics step in which its remaining time runs out.
    for (auto* key : {"EvadeTimer", "bIllegalLedgeTimer"}) {
        const float left = w.get_float(pawn, key);
        if (left > 0.f) w.set_float(pawn, key, left - pc_min(left, dt));
    }
    // Read the active move again after physics and owner timers. Its +11c
    // advances the timer/age even for a newly landed or mounted move.
    if (w.get_bool(pawn, "bUncontrolledSlide") && w.get_byte(pawn, "MovementState") != 38)
        set_move(w, pawn, 38, true);
    if (w.get_byte(pawn, "MovementState") != 0) {
        if (auto* move = active_move(w, pawn)) post_physics_move(w, pawn, move, dt);
    }
    if (!w.is_live(pawn)) return;
    update_leg_rotation(w, pawn, dt);
    if (apt::is_a(pawn, "TdBotPawn")) sp01::tick_bot_legs(w, pawn);
    if (w.prop_of(pawn, "ASPollSlots")) sample_speed(w, pawn, dt);
    if (!apt::is_a(pawn, "TdPlayerPawn")) return;
    auto* audio = audio_instance(w.vm());
    me_tick_zone(w, pawn, dt, audio && audio->ready() ? static_cast<ZoneSounds*>(audio) : nullptr);
    // ATdPlayerPawn 0x012c466f resets a timed modifier only below zero.
    const float left = w.get_float(pawn, "GravityModifierTimer");
    if (left > 0.f) {
        w.set_float(pawn, "GravityModifierTimer", left - dt);
        if (left < dt) w.set_float(pawn, "GravityModifier", 1.f);
    }
}

float me_fall_part(World& w, Object* pawn, float step) {
    constexpr uint8_t MOVE_VaultOver = 9;
    if (!me_vault_keeps_speed || w.get_byte(pawn, "MovementState") != MOVE_VaultOver) return step;
    auto* move = active_move(w, pawn);
    if (!move || !w.get_bool(move, "bUsePreciseLocation")) return step;
    const float timer = w.get_float(move, "Timer");
    return timer > kMeShortStep && timer < step + kMeShortStep ? timer : step;
}

Object* me_current_move(World& w, Object* pawn) { return active_move(w, pawn); }
Rot3 me_vector_rotation(Vec3 v) { return pc_rotation(v); }
Object* me_move_at(World& w, Object* pawn, uint8_t state) { return move_at(w, pawn, state); }
Vec3 me_normal(Vec3 v, float square) { return pc_normal(v, square); }
float me_inv_sqrt(float square) { return detmath::refined_inverse_sqrt(square); }
Vec3 me_safe_normal(Vec3 v, bool planar) { return planar ? pc_flat_normal(v) : pc_safe_normal(v, false); }
Vec3 me_normalized(Vec3 v) {
    const float q = (v.x*v.x + v.y*v.y) + v.z*v.z;
    return q > 1.e-8f ? times(v, detmath::refined_inverse_sqrt(q)) : v;
}
Vec3 me_safe_normal_zyx(Vec3 v) { return pc_safe_normal(v, true); }

// 012BE0F0 / 012B8A30. Test the center and both shoulders before
// projecting the requested displacement onto the edge.
Vec3 me_check_ledge(World& w, Object* pawn, Vec3 delta, uint64_t* batch) {
    const auto state = w.get_byte(pawn,"MovementState");
    const auto before_script = [&] { if (batch) *batch = 0; };
    auto clear = [&] {
        if (state == 47) {
            before_script();
            set_move(w,pawn,1);
        }
        return delta;
    };
    if (!w.get_bool(pawn,"bAvoidLedges") || !w.get_bool(active_move(w,pawn),"bAvoidLedges") ||
        !collision_world()) return clear();
    const auto body = actor_shape(w,pawn).half_extent;
    auto* component = apt::property(pawn,"CollisionComponent").object();
    const auto center = plus(w.get_vec(pawn,"Location"),w.get_vec(component,"Translation"));
    const auto dir = pc_flat_normal(delta);
    const Vec3 right{-dir.y,dir.x,0};
    const auto plus_side = plus(dir,right), minus_side = minus(dir,right);
    const float probe = w.get_float(pawn,"EdgeCheckDistance");
    const float down = body.z + w.get_float(pawn,"EdgeStopMinHeight")+4;
    const float limit = (body.z+w.get_float(pawn,"MaxStepHeight"))/down;
    const float walkable = w.get_float(pawn,"WalkableFloorZ");
    auto ray = [&](Vec3 start,Vec3 end,uint32_t flags) {
        SweepHit h{};
        const uint64_t group = batch ? *batch : 0;
        if (!movement_hit(w,pawn,start,end,{},flags,h,true,true,SweepContact::Any,group,nullptr,group!=0)) h.time = 1;
        return h;
    };
    int misses = 0;
    auto unsupported = [&](Vec3 point) {
        const auto h = ray(point,minus(point,{0,0,down}),0x22df);
        if (h.time > limit || h.normal.z < walkable) ++misses;
        return h.time == 1 || h.normal.z < walkable;
    };
    auto start_timer = [&] {
        if (misses!=2 || w.is_timer_active(pawn,names().make("SlideOffLedge"),pawn)) return false;
        w.set_timer(pawn,.2f,false,names().make("SlideOffLedge"),pawn);
        return true;
    };
    auto skip = [&] {
        const auto v = w.get_vec(pawn,"Velocity");
        const float speed = w.get_float(pawn,"EdgeCheckMaxSpeed");
        const auto hint = w.get_byte(pawn,"MoveActionHint");
        return v.x*v.x+v.y*v.y > speed*speed || hint==3 || hint==4;
    };
    const bool middle = unsupported(plus(plus(center,delta),times(dir,probe)));
    const float side_length = probe+float(distance_xy(delta,{}))*.70710677f;
    const bool positive = unsupported(plus(center,times(plus_side,side_length)));
    const bool scheduled = start_timer();
    if (scheduled && skip()) return clear();
    const bool negative = unsupported(plus(center,times(minus_side,side_length)));
    if (!scheduled) {
        start_timer();
        if (skip()) return clear();
    }
    if (!middle && !positive && !negative) return clear();

    const auto foot = minus(center,{0,0,body.z+8});
    auto diameter = [&](Vec3 direction) {
        const auto offset = times(direction,body.x-4);
        return ray(plus(foot,offset),minus(foot,offset),0x20df);
    };
    auto valid = [&](const SweepHit& h) { return h.time>0 && h.time<1 && h.normal.z<walkable; };
    auto square_xy = [](Vec3 v) { return v.x*v.x+v.y*v.y; };
    Vec3 actual{}, adjusted = delta;
    if (positive && negative) {
        // An edge that no ray finds counts as near. One edge near and the other far: along the near one. Both near: she stops.
        Vec3 along[2]{};
        bool found[2]{}, near[2]{true,true};
        for (int i : {0,1}) {
            const auto h = diameter(i ? plus_side : minus_side);
            if (!(found[i] = valid(h))) continue;
            actual = plus(h.location,{0,0,8});
            const auto n = pc_flat_normal(h.normal);
            along[i] = minus(delta,times(h.normal,dot3(delta,h.normal)));
            const auto offset = times(n,dot3(minus(h.location,center),n)/dot3(n,n));
            near[i] = square_xy(minus(offset,along[i]))<=probe*probe;
        }
        for (int i : {1,0})
            if (found[i] && near[i]) adjusted = near[1-i] ? Vec3{} : along[i];
    } else {
        // The direction of a shoulder is not made unit: that ray is 1.41 times longer.
        const auto h = diameter(middle ? dir : negative ? minus_side : plus_side);
        if (valid(h)) {
            actual = plus(h.location,{0,0,8});
            const auto n = pc_flat_normal(h.normal);
            const auto offset = times(n,dot3(minus(h.location,center),n)/dot3(n,n));
            if (square_xy(offset)-square_xy(delta)<=probe*probe)
                adjusted = minus(delta,times(n,dot3(delta,n)));
        }
    }
    if (adjusted.x==delta.x && adjusted.y==delta.y && adjusted.z==delta.z) return clear();
    if (state==15) return adjusted;
    const auto normal = pc_safe_normal(minus(delta,adjusted),false);
    const auto edge = plus(center,times(normal,w.get_float(pawn,"VertigoEdgeProbingDistance")));
    if (ray(edge,minus(edge,{0,0,w.get_float(pawn,"VertigoEdgeProbingHeight")}),0x22df).time!=1) return clear();
    const auto toward = pc_safe_normal(minus(edge,center),false);
    const auto facing = pc_safe_normal(axis(w.get_rot(pawn,"Rotation")),false);
    if (std::abs(wide_dot(toward,facing))>w.get_float(pawn,"VertigoEffectThreshold") &&
        state==1 && w.get_byte(pawn,"CurrentWalkingState")<4) {
        auto* move = move_at(w,pawn,47);
        const auto separation = minus(actual,w.get_vec(move,"LastActualVertigoEdgePosition"));
        if (move && dot3(separation,separation)>=4) {
            bool eligible = false;
            before_script();
            // 012BE5AE calls 012337C0 on the pawn. FName 020554D0
            // is CanDoMove (011A4977..011A4990), TdPawn export #5877.
            w.event_parms(pawn,"CanDoMove",[](Function* fn,uint8_t* args) {
                auto* p = fn->find_prop(names().make("NewMove"));
                if (!p || p->pk != PropKind::Byte) throw std::runtime_error("unexpected TdPawn.CanDoMove ABI");
                args[p->offset] = 47;
            },[&](Function* fn,const uint8_t* args) {
                if (auto* p = fn->return_prop) eligible = bool_get(p,args+p->offset);
            });
            if (eligible) {
                w.set_vec(move,"LastVertigoEdgePosition",edge);
                w.set_vec(move,"LastActualVertigoEdgePosition",actual);
                set_move(w,pawn,47);
            }
        }
    }
    return w.get_byte(pawn,"MovementState")==47 ? Vec3{} : delta;
}

void me_walk_off_ledge(World& w, Object* pawn) {
    // 012C0778 / 012C0811 supply bCheckCanDo for the normal / world-gated paths.
    set_move(w, pawn, 2, true);
}

double me_pawn_gravity_wide(World& w, Object* pawn) {
    // ATdPawn::GetGravityZ (GOG 0x012b0e90) multiplies the actor/volume
    // gravity by TdPawn.GravityModifier (+0x4e8, default 1). Its answer stays on
    // the x87 stack, so a caller that goes on there does not round it first.
    return (double)(actor_gravity_z(w, pawn)) * w.get_float(pawn, "GravityModifier");
}
float me_pawn_gravity_z(World& w, Object* pawn) { return float(me_pawn_gravity_wide(w, pawn)); }

float me_slide_friction(World& w, Object* pawn) {
    auto* move = active_move(w, pawn);
    return move ? w.get_float(move, "FrictionModifier") : 1.f;
}

Vec3 me_vault_velocity(Vec3 d, float speed, float vertical, float gravity, float dt, bool arc) {
    if (!(dt > 0 && speed > 0)) return {};
    // 0x011fcee3 caps full 3D speed; 0x011fd24c instead caps XY and
    // solves for vertical acceleration over the remaining horizontal time.
    const float distance = detmath::sqrt(d.x * d.x + d.y * d.y + (arc ? 0.f : d.z * d.z));
    const float time = std::max(dt, distance / speed);
    Vec3 v{d.x / time, d.y / time, d.z / time};
    if (arc) {
        if (d.z >= 0)
            v.z = std::min(d.z / dt, distance > 0.f ? 2.f * d.z / time : 640.f);
        else {
            // PLM_Jump solves the acceleration even on the final XY
            // step. Only a strictly vertical drop uses gravity.
            const float acceleration = distance > 0.f
                ? 2.f * (d.z - vertical * time) / (time * time) : -std::fabs(gravity);
            v.z = std::max(d.z / dt, vertical + acceleration * dt);
        }
    }
    return v;
}

MeParkourInput::MeParkourInput(Linker& linker) {
    auto* type = linker.find_class("Engine.AnimSequence");
    if (!type) throw std::runtime_error("missing AnimSequence");
    const Name retain[]{names().make("LadderEnterTop"), names().make("LadderExitTopLeftHand"),
                        names().make("LadderExitTopRightHand"), names().make("PipeExitTopLeftHand"),
                        names().make("PipeExitTopRightHand"),
                        names().make("walkbalancefalloffleft"), names().make("walkbalancefalloffright"),
                        names().make("fallinglandroll"), names().make("landingroll")};
    // Taking a weapon switches both meshes to animation sets outside the
    // unarmed pawn defaults. Keep the snatch and equip clips before release:
    // OnCustomAnimEnd must fire to leave MOVE_Disarm and equip the weapon.
    const Name disarm[]{names().make("SnatchBack"), names().make("SnatchFwd"),
                        names().make("SnatchFwd2"), names().make("SnatchFwd3"),
                        names().make("unholster"), names().make("standready"), names().make("runfwdready"),
                        names().make("throwaway")};
    std::vector<Object*> weapon_clips;
    auto* p = type->find_prop(names().make("SequenceName"));
    if (!p || p->pk != PropKind::Name) throw std::runtime_error("missing SequenceName");
    for (auto* o : linker.objects()) {
        if (!o || !o->props || !o->is_a(type)) continue;
        Name name;
        std::memcpy(&name, o->props + p->offset, sizeof name);
        if (o->outer && std::find(std::begin(disarm), std::end(disarm), name) != std::end(disarm)) {
            const auto set = names().str(o->outer->name);
            if (set.rfind("AS_C1P_", 0) == 0 || set.rfind("AS_F3P_", 0) == 0)
                weapon_clips.push_back(o);
        }
        if (std::find(std::begin(retain), std::end(retain), name) == std::end(retain)) continue;
        AnimSequence seq;
        std::string why;
        if (!load_anim_sequence(o, &seq, &why) || seq.tracks.empty() || seq.tracks[0].rot.empty())
            throw std::runtime_error("cannot read parkour root " + o->path() + ": " + why);
        roots_.emplace(o, Clip{std::move(seq.tracks[0]), seq.length});
    }
    animtree_retain_native_assets(linker, weapon_clips, "TdMove_Disarm", true);
}

bool MeParkourInput::move_by_clip(World& w, Object* pawn, float dt) {
    const auto step = std::exchange(step_, {});
    const bool carried = std::exchange(carried_, false);
    auto* mesh = component(w, pawn, "Mesh");
    if (!(dt > 0) || !mesh || w.get_byte(pawn, "MovementState") != step_state_) return false;
    // The clip lost its weight in the last tick of her mesh and its event took the root motion away. The move ends one
    // tick later: until then she flies on with the speed of the clip (00EFC460, no root motion in mode 2).
    if (carried && w.get_byte(mesh, "RootMotionMode") == 2) return carried_ = true;
    if ((!step.x && !step.y && !step.z) || w.get_byte(mesh, "RootMotionMode") != 3) return false;
    me_fly_by(w, pawn, dt, step);  // she keeps the speed of this step when the clip ends
    carried_ = true;
    return false;
}

void MeParkourInput::take_root_motion(World& w, Object* pawn) {
    // The PC samples the clip before the mesh follows the turn of this tick: her path is one more tick behind her body.
    const int body = w.get_rot(pawn, "Rotation").yaw, behind = std::exchange(body_yaw_, body);
    const auto state = w.get_byte(pawn, "MovementState");
    auto* mesh = component(w, pawn, "Mesh");
    const bool ladder = state == 21 || state == 22;
    const bool balance_fall = state == 29 && w.get_bool(active_move(w, pawn), "bHasFallen");
    auto* move = active_move(w, pawn);
    // The clip turns her in the tick of her mesh. Here only the end of a turn on a bar or in the air: the pawn's callback
    // of the root motion checks the active mesh and sequence before it reverses the grip. The event clears the flag, so
    // the loss of weight does not call it again.
    if ((state == 60 || state == 25) && w.get_bool(pawn, "bIsUsingRootRotation")) {
        auto* node = w.get_object(move, "CurrentCustomAnimNode");
        if (node && (state == 60 || w.get_name(node, "AnimSeqName") == names().make("JumpTurnFly")) &&
            !w.get_bool(node, "bPlaying") && w.get_bool(node, "bCauseActorCeaseRelevant"))
            w.event(node, "OnCeaseRelevant");
    }
    if (!((ladder || balance_fall) && mesh && w.get_byte(mesh, "RootMotionMode") == 3)) {
        last_clip_ = nullptr;
        return;
    }
    auto* node = w.get_object(move, "CurrentCustomAnimNode");
    if (!node) {
        last_clip_ = nullptr;
        return;
    }
    auto* tree = animtree_runtime_for_object(w, node);
    auto* clip = tree ? tree->find_sequence(w.get_name(node, "AnimSeqName")) : nullptr;
    const auto it = roots_.find(clip);
    if (it == roots_.end()) throw std::runtime_error("no retained root for " + names().str(w.get_name(node, "AnimSeqName")));
    const auto& anim = it->second;
    const float time = w.get_float(node, "CurrentTime");
    Vec3 from{}, to{};
    Quat q0{}, q1{};
    const float start = last_clip_ == clip && last_time_ <= time ? last_time_ : 0.f;
    sample_track(anim.root, start, anim.length, false, &from, &q0, AnimBasis::PcRoot);
    sample_track(anim.root, time, anim.length, false, &to, &q1, AnimBasis::PcRoot);
    last_clip_ = clip;
    last_time_ = time;
    // The shared pose graph can already consume RMM_Accel. Only supply
    // the missing slot delta, in the PC rig's (+Z forward, -Y up) axes.
    const auto v = w.get_vec(mesh, "RootMotionVelocity");
    if (balance_fall && !w.get_bool(node, "bPlaying") && w.get_bool(node, "bCauseActorCeaseRelevant"))
        w.event(node, "OnCeaseRelevant");  // TdMove_Balance schedules GoIntoFalling. The event clears the flag.
    if (balance_fall && (v.x || v.y || v.z)) return;
    // LadderEnterTop's translation stays in its starting frame as the
    // root turns the pawn through 180 degrees to face the ladder.
    const auto yaw = state == 22 ? w.get_rot(w.get_object(move, "Ladder"), "Rotation").yaw + 32768 : behind;
    const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    // The fall clips use Faith's mesh RotOrigin (0,-16384,16384): +X is left.
    const float forward = to.z - from.z, right = balance_fall ? from.x - to.x : to.x - from.x;
    const Vec3 delta{x*forward - y*right, y*forward + x*right, from.y - to.y};
    step_ = {step_.x + delta.x, step_.y + delta.y, step_.z + delta.z};
    step_state_ = state;
    // The PC top exit changes to Walking through the sequence's
    // OnCeaseRelevant -> TdPawn -> TdMove_Climb callback.
    if (state == 21 && !w.get_bool(node, "bPlaying"))
        w.event(node, "OnCeaseRelevant");
}

namespace {
// WalkThrough.IsTouchingCheckpoint iterates TouchingActors again when the
// move changes. Sending Touch alone loses the contact during the approach.
void set_checkpoint_touch(World& w, Object* actor, Object* other, bool inside) {
    auto* p = w.prop_of(actor, "Touching");
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (!inner || inner->pk != PropKind::Object || prop_element_stride(inner) != sizeof(Object*))
        throw VmError{"unexpected Actor.Touching ABI"};
    ScriptArray a;
    std::memcpy(&a, actor->props + p->offset, sizeof a);
    auto** entries = static_cast<Object**>(a.data);
    int index = 0;
    while (index < a.num && entries[index] != other) ++index;
    if (inside == (index < a.num)) return;
    if (inside) {
        array_resize(a, a.num + 1, sizeof(Object*));
        static_cast<Object**>(a.data)[index] = other;
        note_reference(actor, other);
    } else {
        std::move(entries + index + 1, entries + a.num, entries + index);
        array_resize(a, a.num - 1, sizeof(Object*));
    }
    std::memcpy(actor->props + p->offset, &a, sizeof a);
}
}  // namespace

void MeParkourInput::check_checkpoints(MeWorld& session, Object* pawn) {
    auto& w = session.world;
    auto* game = w.get_object(w.world_info(), "Game");
    const auto challenge = w.get_byte(game, "ActiveMovementChallenge");
    if (challenge != challenge_ || pawn != checkpoint_pawn_) {
        for (const auto& cp : checkpoints_) {
            if (!cp.inside) continue;
            if (w.is_live(checkpoint_pawn_)) set_checkpoint_touch(w, checkpoint_pawn_, cp.volume, false);
            if (w.is_live(cp.volume)) set_checkpoint_touch(w, cp.volume, checkpoint_pawn_, false);
        }
        checkpoints_.clear();
        checkpoint_pawn_ = pawn;
        challenge_ = challenge;
        auto* cp = w.linker().find_class("TdGame.TdTutorialCheckpoint");
        if (!cp || !challenge) return;
        size_t cursor = 0;
        while (auto* a = w.next_actor_of_class(cp, &cursor)) {
            if (!w.get_bool(a, "bActive")) continue;
            auto* volume = w.get_object(a, "TouchVolume");
            if (!volume) continue;
            const bool primitive = actor_shape(w, volume).valid();
            auto* brush = primitive ? nullptr : component(w, volume, "BrushComponent");
            if ((primitive || brush) && std::none_of(checkpoints_.begin(), checkpoints_.end(),
                                      [&](const auto& c) { return c.volume == volume; }))
                checkpoints_.push_back({volume, brush, false});
        }
    }
    if (checkpoints_.empty()) return;
    const auto body = actor_shape(w, pawn);
    if (!body.valid()) return;
    const auto pos = body.location;
    const bool dropping = w.get_byte(pawn, "MovementState") == 2 && w.get_byte(pawn, "OldMovementState") == 3;
    for (auto& cp : checkpoints_) {
        if (!w.is_live(cp.volume)) continue;
        if (!cp.brush) {
            // The shared touch pass owns these primitives. WalkThrough checks
            // the ledge on landing, after that pass has ended the touch.
            // Retain the last overlap for one tick after release, and only
            // for the script's TouchingActors query. Never resend Touch.
            if (!dropping && !cp.inside) {
                cp.release_contact = false;
                continue;
            }
            const bool touching = volume_encompasses(w, cp.volume, pawn);
            const bool keep = dropping && cp.release_contact && !touching;
            if (keep != cp.inside && !touching) set_checkpoint_touch(w, pawn, cp.volume, keep);
            cp.release_contact = dropping && touching;
            cp.inside = keep;
            continue;
        }
        // A surface contact also counts when the cylinder centre is outside.
        // A cylinder wholly inside a closed SP00 brush intersects no triangle.
        const bool inside = session.volumes.trace(pos, pos, body.half_extent, cp.brush).hit ||
            (session.volumes.trace(pos, {pos.x,pos.y,pos.z+32768}, {}, cp.brush).hit &&
             session.volumes.trace(pos, {pos.x,pos.y,pos.z-32768}, {}, cp.brush).hit);
        if (inside == cp.inside) continue;
        cp.inside = inside;
        set_checkpoint_touch(w, pawn, cp.volume, inside);
        set_checkpoint_touch(w, cp.volume, pawn, inside);
        // TdCheckpointVolume.Touch notifies its registered listeners. The game
        // checks order and completion criteria, not the movement layer.
        w.event_parms(cp.volume, inside ? "Touch" : "UnTouch", [&](Function* fn, uint8_t* args) {
            auto* other = fn->find_prop(names().make("Other"));
            if (!other || other->pk != PropKind::Object) throw VmError{"unexpected checkpoint Touch ABI"};
            std::memcpy(args + other->offset, &pawn, sizeof pawn);
        });
        if (!w.is_live(pawn) || w.get_byte(game, "ActiveMovementChallenge") != challenge) break;
    }
}

namespace {
// Where a move is along its volume. The PC divides by the samples, not by the segments.
Vec3 volume_place(World& w, Object* move, Object* volume, Vec3 at, Vec3& direction) {
    const Spline path(w, volume);
    Vec3 point;
    const float param = me_closest_spline_point(path.points, path.count, at, point, pc_trunc(w.get_float(move, "CurrentParamOnCurve")));
    w.set_float(move, "CurrentParamOnCurve", param);
    direction = slope(w, volume, param / float(path.count));
    return point;
}

// UWorld::MoveActor with a small step to the middle of the volume. Without a step nothing asks the world.
void pull_to_volume(World& w, Object* pawn, Vec3 pos, Vec3 delta, bool td_extent) {
    Vec3 end{pos.x + delta.x, pos.y + delta.y, pos.z};
    if (end.x == pos.x && end.y == pos.y) return;
    const auto extent = actor_shape(w, pawn).half_extent;
    const auto filter = blocking_volume_trace_filter(pawn);
    LineTraceQuery query{};
    query.filter = &filter;
    query.td_move_extent = query.past_end = td_extent;
    SweepHit hit;
    if (collision_world()->sweep_cylinder(pos, end, extent.x, extent.z, &hit, &delta, &query)) {
        if (td_extent) {
            me_trace::component_contact(hit, pos, end, extent);
            end = plus(pos, times(delta, hit.time));
        } else {
            end = hit.location;
        }
    }
    w.set_vec(pawn, "Location", end);
}

// UTdMove_LedgeWalk::TickMove (0x0120a530), after the tick of the class above.
// She looks along the wall normal, less its part along the curve.
void advance_ledgewalk(World& w, Object* pawn, Object* move, Object* volume, float dt) {
    const auto pos = w.get_vec(pawn, "Location");
    Vec3 t;
    const auto point = volume_place(w, move, volume, pos, t);
    const auto floor = w.get_vec(volume, "FloorNormal"), wall = w.get_vec(volume, "WallNormal");
    const Vec3 c{floor.z*t.y - floor.y*t.z, floor.x*t.z - floor.z*t.x, floor.y*t.x - floor.x*t.y};
    const float k = ((wall.z*c.z + wall.y*c.y) + wall.x*c.x) / ((c.y*c.y + c.x*c.x) + c.z*c.z);
    const auto face = pc_flat_normal(times(c, k));
    const auto v = times(pc_flat_normal(t), w.get_float(move, "StrafeSpeed"));
    w.set_vec(pawn, "Velocity", v);
    w.set_vec(pawn, "Acceleration", v);
    if (!w.get_bool(move, "bUsePreciseRotation")) w.set_rot(pawn, "Rotation", pc_rotation(face));
    const Vec3 right{face.y*-1.f - face.z*0.f, face.z*0.f - face.x*-1.f, face.x*0.f - face.y*0.f};
    const auto r = pc_normal(right, (right.x*right.x + right.z*right.z) + right.y*right.y);
    const auto a = w.get_vec(pawn, "Acceleration");
    w.set_float(move, "StrafeFactor", (a.y*r.y + a.z*r.z) + a.x*r.x);
    const float pull = dt*10.f;
    pull_to_volume(w, pawn, pos, {(point.x-pos.x)*pull, (point.y-pos.y)*pull, 0.f}, true);
}

// UTdMove_Balance::TickMove (0x0120a280), after the tick of the class above. PlayerBalanceWalk
// has already encoded the stick in the transverse part of Acceleration.
void update_balance(World& w, Object* pawn, Object* move, float dt) {
    auto* controller = w.get_object(pawn, "Controller");
    if (!controller || w.get_bool(move, "bHasFallen")) return;
    const auto rot = w.get_rot(pawn, "Rotation");
    const auto f = axis(rot);
    const auto a = w.get_vec(pawn, "Acceleration"), v = w.get_vec(pawn, "Velocity");
    const float control = std::clamp((a.z*(f.x*0.f - f.y*0.f) + a.y*(f.z*0.f - f.x)) + a.x*(f.y - f.z*0.f), -1.f, 1.f);
    const float camera = std::clamp(float(signed_yaw(wrap_sub(w.get_rot(controller, "Rotation").yaw, rot.yaw))) * (1.f/8192.f), -1.f, 1.f);
    const float speed = float(std::sqrt(double(v.y)*v.y + double(v.x)*v.x) * (1.f/300.f));
    const float scale = w.get_float(move, "SpeedInfluence") * std::min(speed, 1.f) + 1.f;
    const float old = w.get_float(move, "BalanceFactor");
    const float lean = float(std::sin(double(old) * 1.570796327f));
    const float force = ((w.get_float(move, "CameraInfluence")*camera + w.get_float(move, "GravityInfluence")*lean) +
                         w.get_float(move, "ControlInfluence")*control) + w.get_float(move, "ExternalForce");
    const float balance = std::clamp(force*scale*dt + old, -1.f, 1.f);
    w.set_float(move, "BalanceFactor", balance);
    if (w.get_bool(move, "bIsInDangerMode")) {
        const float elapsed = w.get_float(move, "CounterTimer") + dt;
        w.set_float(move, "CounterTimer", elapsed);
        if (elapsed > w.get_float(move, "TimeToCounter")) {
            w.event(move, "Falloff");
            return;
        }
        if (std::fabs(balance) <= .9f) w.set_bool(move, "bIsInDangerMode", false);
    } else if (std::fabs(balance) >= 1.f) {
        w.set_float(move, "CounterTimer", 0.f);
        w.set_bool(move, "bIsInDangerMode", true);
    }
}

// UTdMove_Balance +11c (0x011fa570), after the timer: she looks along the beam and
// comes back to its middle, the faster she walks the sooner.
void finish_balance(World& w, Object* pawn, Object* move, float dt) {
    auto* volume = w.get_object(move, "Volume");
    if (w.get_bool(move, "bHasFallen") || !w.get_object(pawn, "Controller") || !w.is_live(volume)) return;
    const auto pos = w.get_vec(pawn, "Location");
    Vec3 d;
    const auto point = volume_place(w, move, volume, pos, d);
    if (!w.get_bool(move, "bIsFacingForward")) d = times(d, -1.f);
    d.z = 0.f;
    const auto v = w.get_vec(pawn, "Velocity");
    const float s = float(std::sqrt(double(v.x)*v.x + double(v.y)*v.y) * (1.f/300.f));
    w.set_rot(pawn, "Rotation", pc_rotation(pc_safe_normal(d, false)));
    pull_to_volume(w, pawn, pos, {(point.x-pos.x)*dt*10.f*s, (point.y-pos.y)*dt*10.f*s, 0.f}, false);
}
}  // namespace

// The selected PhysicsVolume calls PawnEnteredVolume and PawnLeavingVolume.
// TdPawn.Tick invokes PawnUpdate for a latent volume. Each script checks
// CanDoMove and supplies the volume to the move, including a consumed grip.
// UTdMove_ZipLine::TickMove (0x01209400). It does not call the tick of the class above.
void me_tick_zipline(World& w, Object* pawn, Object* move, float dt) {
    auto* volume = w.get_object(move, "ZipLine");
    if (!w.is_live(volume)) return;
    const auto pos = w.get_vec(pawn, "Location");
    const Vec3 hands{pos.x, pos.y, pos.z - w.get_vec(move, "HangOffset").z};
    const Spline zip(w, volume);
    Vec3 cable;
    const float t = me_closest_spline_point(zip.points, zip.count, hands, cable, pc_trunc(w.get_float(move, "CurrentParamOnCurve")));
    w.set_float(move, "CurrentParamOnCurve", t);
    const auto step = me_zipline_step(zip.points, zip.count, t, hands, w.get_vec(pawn, "Velocity"), dt,
                                      me_pawn_gravity_wide(w, pawn), w.get_float(move, "MinZipVelocity"), w.get_float(move, "MinZipAcceleration"));
    w.set_vec(pawn, "Velocity", step.velocity);
    if (!step.on_cable) {
        set_move(w, pawn, 2);
        return;
    }
    w.set_vec(pawn, "Acceleration", step.acceleration);
    // The animation anticipates an impact, then the script takes over near the post.
    // Its release timer must not restart on every contact.
    const Vec3 from{hands.x, hands.y, hands.z - 40.f};
    const auto ahead = [&](float distance) { return plus(times(pc_safe_normal(w.get_vec(pawn, "Velocity"), false), distance), from); };
    auto extent = actor_shape(w, pawn).half_extent;
    extent.z *= .5f;
    const auto status = w.get_byte(move, "ZipLineStatus");
    SweepHit hit;
    if (pc_local_trace(w, pawn, hit, ahead(status == 0 ? 600.f : status == 2 ? 2.f : 20.f), from, extent, 0x22ce)) {
        if (status == 1) w.event(move, "PlayForwardImpact");
        else if (status == 0) {
            w.event(move, "PrepareForForwardImpact");
            w.set_byte(move, "ZipLineStatus", 1);
        } else if (status == 2) {
            w.set_vec(pawn, "Velocity", {});
            w.set_vec(pawn, "Acceleration", {});
        }
    }
    w.set_vec(move, "CurrentLookAtPoint", ahead(600.f));
}

static void advance_traversal(World& w, Object* pawn, Object* move, uint8_t state, float dt) {
    if (state == 28) {
        me_tick_zipline(w, pawn, move, dt);
    } else if (state == 29) {
        update_balance(w, pawn, move, dt);
    } else if (state == 30) {
        // The script keeps Volume for the 0.2 s exit timer.
        if (auto* volume = w.get_object(move, "Volume"); w.is_live(volume)) advance_ledgewalk(w, pawn, move, volume, dt);
    }
}

void me_tick_player_move(World& w, Object* pawn, float dt) {
    if (!w.is_live(pawn)) return;
    tick_move(w, pawn, dt);
    if (w.get_bool(pawn, "bIsPlayingSlideEffect")) {
        const float left = w.get_float(pawn, "SlideEffectUpdateTimer")-dt;
        w.set_float(pawn, "SlideEffectUpdateTimer", left);
        if (0 > left) {
            w.set_float(pawn, "SlideEffectUpdateTimer", .2f);
            w.event(pawn, "UpdateSlideEffect");
        }
    }
    bool carried = false;
    if (auto* q = ParkourTick::current; q && q->pawn == pawn && w.is_live(pawn)) {
        // A clip that take_root_motion reads itself is the flight of this tick, until it ends.
        carried = q->input.samples_clip() && w.get_byte(w.get_object(pawn, "Mesh"), "RootMotionMode") == 3;
        if (q->input.move_by_clip(w, pawn, dt)) carried = false;
    }
    if (!carried) fly_after_move(w, pawn, dt);
}

void MeParkourInput::release(uint32_t buttons, const Send& send) {
    for (const auto& b : bindings) {
        if (!(held_ & buttons & b.button)) continue;
        held_ &= ~b.button;
        if (b.release) send(b.release);
    }
}

void MeParkourInput::update(uint32_t buttons, const Send& send, uint32_t again) {
    const uint32_t pressed = buttons & (~down_ | again);
    down_ = buttons;
    release(~buttons | again, send);
    for (const auto& b : bindings) {
        if (!(pressed & b.button)) continue;
        held_ |= b.button;
        if (b.press) send(b.press);
    }
}

// The clip of the wall kick (move 62) ends with the walk and nothing under her. The buttons of the next tick are the only ones
// that still find her there. A press now is what a notch of the wheel is on the PC, a press and a release.
void MeParkourInput::press_after_kick(World& w, Object* pawn, uint32_t buttons, const Send& send) {
    const bool live = pawn && w.is_live(pawn);
    const int move = live ? w.get_byte(pawn, "MovementState") : 0;
    const bool ended = std::exchange(kicked_, move == 62) && move == 1;
    if (!ended || !(buttons & held_ & MeL1) || w.get_byte(pawn, "Physics") != PHYS_Walking || w.get_object(pawn, "Base")) return;
    send("Jump");
    send("StopJump");
}

uint32_t MeParkourInput::actions(uint32_t buttons) const {
    if (!shoulders_swapped_) return buttons;
    return (buttons & ~uint32_t(MeL1 | MeL2)) | (buttons & MeL1 ? MeL2 : 0) | (buttons & MeL2 ? MeL1 : 0);
}

void MeParkourInput::bind(const Object* player_input) {
    const auto list = apt::property(player_input, "Bindings");
    if (!list.data) return;
    bind([&](const char* key, std::string& command) {  // Engine.Input.GetBind: the last one counts
        const Name name = names().make(key);
        for (int32_t i = list.array().num; i-- > 0;) {
            const auto bound = list.element(i);
            if (!(bound.field("Name").as<Name>(PropKind::Name) == name)) continue;
            command = str_get(bound.field("Command").as<ScriptArray>(PropKind::Str));
            return true;
        }
        return false;
    });
}

void MeParkourInput::bind(const std::function<bool(const char*, std::string&)>& command) {
    std::string wanted;
    if (command("XboxTypeS_LeftShoulder", wanted)) shoulders_swapped_ = wanted == "GBA_LookBehind";
    if (command("XboxTypeS_LeftX", wanted)) sticks_swapped_ = wanted == "GBA_Turn_Gamepad";
}

static MeParkourInput::Send commands(World& w, Object* controller) {
    return [&w, controller](const char* command) {
        if (!player_script_exec(w, controller, command))
            throw std::runtime_error(std::string("unhandled ME input: ") + command);
    };
}

void MeParkourInput::flush(World& w, Object* controller) { release(~0u, commands(w, controller)); }

bool MeParkourInput::tick(MeWorld& session, const PadSample& pad) {
    PadSample sample = pad;
    sample.buttons = actions(pad.buttons);
    sample.again = actions(pad.again);
    auto& w = session.world;
    auto* player = w.local_player();
    if (!player || !player->player_input()) throw std::logic_error("no active ME player");
    auto* pawn = w.get_object(player->controller(), "Pawn");
    ladders_.refresh(session);
    const ParkourTick tick(session, ladders_, *this, pawn);
    // TdPlayerController.UpdateReactionTime updates GameSpeed each tick.
    // Pad samples and audio use wall time. Apply the previous tick's scale
    // once to the world, including the melee timer and animation graph.
    const float dilation = w.get_float(w.world_info(), "TimeDilation");
    const float game_dt = dilation > 0.f && dilation != 1.f ? sample.dt * dilation : sample.dt;
    const auto prepare = [&](bool active, float& dt) {
        player->begin_frame();
        if (active) {
            player->set_axis("aBaseY", pad_binding_axis(sample.ly, true, .3f));
            player->set_axis("aStrafe", pad_binding_axis(sample.lx, false, .3f));
            player->set_axis("aTurn", pad_binding_axis(sample.rx, false, .3f));
            player->set_axis("aLookUp", pad_binding_axis(sample.ry, false, .3f));
            if (sample.buttons & MeL1) player->set_axis("aUp", 100.f * dt);
        }
        if (active && me_auto_kick_glitch) press_after_kick(w, pawn, sample.buttons, commands(w, player->controller()));
        update(active ? sample.buttons : sample.buttons & MeStart, commands(w, player->controller()), active ? sample.again : 0);
        return true;
    };
    const bool gameplay = w.tick(game_dt, std::cref(prepare));
    if (gameplay && pawn && w.is_live(pawn)) {
        take_root_motion(w, pawn);
        // Flying is driven by the traversal move.
        const auto mode = w.get_byte(pawn, "Physics");
        if (mode == PHYS_Flying)
            tick_actor_collision(w, pawn);
        if (w.is_live(pawn)) check_checkpoints(session, pawn);
    }
    perf::RootZone<perf::RootAudio> audio;
    audio_tick(sample.dt, !gameplay);
    return gameplay;
}

// TdPlayerInput.PreProcessInput, a script of the game: SetInputHint, then the look. SetInputHint says which way the stick
// is held: forward above .8, but the side wins above .3. The PC gives it axes with 30% cut off each, so up to 30.7 degrees
// off are still forward. With the round dead zone of the port it is 17.5. Where the script says neither forward nor back it
// is asked again with the axes of the PC, and only a forward or a back of that second time counts. So nothing that the
// stick does today is lost: a half push to the side, a dodge jump, the stick let go before a ledge takes "up".
void input_with_forward_hint(Vm& vm, Frame& f, Object* input, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pc = input->outer;
    w.event(pc, "SetInputHint");
    auto* pawn = w.get_object(pc, "myPawn");
    const auto sideways = [](uint8_t hint) { return hint != 3 && hint != 4; };
    const auto& raw = vm.me_state->stick_axes;
    vm.me_state->side_hint = 0;
    const auto slides = [&] {
        auto* move = me_forward_hint_keep_ours ? active_move(w, pawn) : nullptr;
        return move && (apt::is_a(move, "TdMove_Slide") || apt::is_a(move, "TdMove_RumpSlide"));
    };
    if (pawn && (raw[0] != 0.f || raw[1] != 0.f) && sideways(w.get_byte(pawn, "MoveActionHint")) && !slides()) {
        const auto hint = w.get_byte(pawn, "MoveActionHint");
        const bool most = w.get_bool(pawn, "bMoveActionMax");
        const float forward = w.get_float(input, "aBaseY"), side = w.get_float(input, "aStrafe");
        const bool passed = w.get_bool(pc, "bLeftThumbStickPassedDeadZone");
        w.set_float(input, "aBaseY", float(PadBindingAxis{raw[0], .3f, 1.f}));
        w.set_float(input, "aStrafe", float(PadBindingAxis{raw[1], .3f, 1.f}));
        w.event(pc, "SetInputHint");
        w.set_float(input, "aBaseY", forward);
        w.set_float(input, "aStrafe", side);
        w.set_bool(pc, "bLeftThumbStickPassedDeadZone", passed);
        if (sideways(w.get_byte(pawn, "MoveActionHint"))) {
            w.set_byte(pawn, "MoveActionHint", hint);
            w.set_bool(pawn, "bMoveActionMax", most);
        } else {
            vm.me_state->side_hint = hint;
        }
    }
    if (w.get_bool(input, "bViewAccelEnabled") && w.get_float(input, "aTurn") != 0.f)
        w.event_parms(input, "ViewAcceleration", [&](Function* fn, uint8_t* args) {
            auto* p = fn->find_prop(names().make("DeltaTime"));
            if (!p || p->pk != PropKind::Float) throw VmError{"unexpected ViewAcceleration signature"};
            std::memcpy(args + p->offset, &dt, sizeof dt);
        });
    const float sensitivity = w.get_float(input, "SensitivityMultiplier");
    for (const char* axis : {"aTurn", "aLookUp"}) w.set_float(input, axis, w.get_float(input, axis) * sensitivity);
}

void register_forward_hint(Vm& vm) {
    constexpr const char* path = "TdGame.TdPlayerInput.PreProcessInput";
    auto* fn = static_cast<Function*>(vm.linker().find(path, "Function"));
    if (!fn) throw std::runtime_error(std::string("missing ME declaration: ") + path);
    fn->func_flags |= FUNC_Native;  // it replaces a script, which the table of natives refuses
    vm.register_native(path, input_with_forward_hint);
}

void register_me_parkour_natives(World& world, Vm& vm) {
    if (vm.world != &world) throw std::logic_error("ME parkour needs the prepared world");
    register_me_swing_natives(vm);
    // Landing spawns a pooled dust emitter. The HUD also writes streak
    // parameters while running. Use the existing engine lifecycle for both.
    if (!world.particle_life()) {
        ParticleLifeConfig config;
        config.visual = config.level_by_distance = particles::looks().size() != 0;  // the console has pictures for them
        world.enable_particle_life(config);
    }
    register_particle_natives(vm, world);
    register_me_ladder_natives(vm);
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"TdGame.TdMove_Jump.IsOkToJump", is_ok_to_jump},
        {"TdGame.TdMove_BotJump.GetPreciseLandingLocation", landing_place_native},
        {"TdGame.TdMove_JumpBot_Base.GetPreciseLandingLocation", landing_place_native},
        {"TdGame.TdMove_BotLanding.CalculateLandingStretch", landing_stretch_native},
        {"TdGame.TdMove_VaultBot.GetPreciseLocation", bot_vault_location},
        {"TdGame.TdMove_VaultBot.GetPreciseRotation", bot_vault_rotation},
        {"TdGame.TdMove_Barge.FindAdditionalTargets", barge_targets},
        {"TdGame.TdSkeletalMeshComponent.GetPhysicalMaterialFromBone", bone_material},
        {"TdGame.TdMovementVolume.FindClosestPointOnDSpline", closest_on_spline},
        {"TdGame.TdMovementVolume.GetSlopeOnSpline", spline_slope},
        {"TdGame.TdMove.FindLedgeInFrontOfPlayer", find_ledge_in_front},
        {"TdGame.TdMove.FindLedge", find_ledge_native<false>},
        {"TdGame.TdMove.FindLedgeEx", find_ledge_native<true>},
        {"TdGame.TdMove.TestCanUnCrouch", test_can_uncrouch},
        {"TdGame.TdMove.GetLastMovementTraceInfoStatic", get_last_movement_trace_info_static},
        {"TdGame.TdMove_Slide.FloorDeclineTooSteep", floor_decline_too_steep},
        {"TdGame.TdMove_WallClimb.CheckDoubleJump", check_double_jump},
        {"TdGame.TdMove_WallClimb.DetectPossibleHandPlant", detect_hand_plant},
        {"TdGame.TdMove.MovementTrace", movement_trace},
        {"TdGame.TdMove.MovementTraceForBlockingBetweenActors", trace_between_actors},
        {"TdGame.TdMove.CalculateRelativeExtent", calculate_relative_extent},
        {"TdGame.TdMove.GetMovementExclusionVolume", exclusion_volume},
        {"TdGame.TdMove.GetAimMode", get_aim_mode},
        {"TdGame.TdMove_WallRun.FindWallForward", find_wall<false>},
        {"TdGame.TdMove_WallRun.FindWallSide", find_wall<true>},
        {"TdGame.TdMove_Grab.CheckWallLegPlacement", check_legs},
        {"TdGame.TdMove_Grab.IsHangingFree", hanging_free},
        {"TdGame.TdMove_GrabTransfer.CheckContextMove", grab_transfer},
        {"TdGame.TdAnimNodeBlendList.SetActiveMove", set_active_move},
        {"TdGame.TdHudEffect_ReactionTime.ActivateCharged", activate_charged},
        {"TdGame.TdHudEffectManager.DisplayHit", display_hit},
        {"TdGame.TdMove_Landing.IsLandingOnSoftObject", landing_surface},
        {"TdGame.TdPlayerPawn.CheckValidFloor", check_valid_floor},
        {"TdGame.TdPawn.SetTargetMeshZ", set_target_mesh_z},
        {"TdGame.TdPawn.UpdateLegToWorldMatrix", update_leg_matrix},
        {"TdGame.TdPawn.OffsetMeshXY", offset_mesh_xy},
        {"TdGame.TdPawn.GetAverageSpeed", average_speed},
        {"TdGame.TdPawn.PlayCustomAnim", play_custom_anim},
        {"TdGame.TdAnimNodeSlot.SetBlendOutTime", set_slot_blend_out_time},
        {"TdGame.TdPawn.SetCustomAnimsBlendOutTime", set_custom_anims_blend_out_time},
        {"TdGame.TdPawn.GetCustomAnimation", get_custom_animation},
        {"Engine.Actor.PlaySound", play_sound},
        {"Engine.Actor.Move", move_actor},
        {"Engine.Actor.IsOverlapping", is_overlapping},
    };
    for (const auto& e : entries)
        if (!vm.register_native(e.path, e.fn))
            throw std::runtime_error(std::string("missing ME declaration: ") + e.path);
    if (me_forward_hint) register_forward_hint(vm);
}
}  // namespace amr
