// Matinee: see matinee.h and docs/MATINEE.md. The engine order implemented
// here:
//   activation: USeqAct_Interp::Activated dispatches the input link; the first
//   play resolves the InterpData through the "Data" variable link, binds the
//   group actors through the links named after each group, saves their
//   transforms and starts the position clock;
//   each world tick: Position advances with PlayRate and the direction, the
//   per-group tracks are evaluated at the new position (move, float/vector/
//   colour property, visibility, event), and a non-looping action fires
//   Completed or Reversed and restores the actors' physics.
#include "matinee.h"
#include "engine_events.h"
#include "face_anim.h"
#include "checkpoint_store.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "actor_collision.h"
#include "animtree.h"
#include "audio_runtime.h"
#include "kismet.h"
#include "me_fade.h"
#include "me_matinee.h"
#include "me_world.h"
#include "mover_push.h"
#include "movement.h"
#include "particle_life.h"
#include "particle_source.h"
#include "player.h"
#include "perf.h"
#include "props.h"
#include "ue_math.h"
#include "world.h"
#include "detmath.h"
#include "host_checks.h"

namespace amr {
bool base_list_slow = std::getenv("ME_BASE_LIST_SLOW") != nullptr;
bool matinee_keys_slow = std::getenv("ME_MATINEE_KEYS_SLOW") != nullptr;
namespace {
#if ME_HOST_CHECKS
// ME_CHECK_BASE_LIST=1: each reader also builds the index from all the actors and compares, order included.
struct BaseCheck {
    const bool on = std::getenv("ME_CHECK_BASE_LIST") != nullptr;
    unsigned long long reads = 0, moves = 0, rebuilds = 0, wrong = 0;
    ~BaseCheck() {
        if (on) std::printf("ME_CHECK_BASE_LIST reads=%llu moves=%llu rebuilds=%llu wrong=%llu\n", reads, moves, rebuilds, wrong);
    }
} base_check;
#endif

constexpr uint8_t kPhysInterpolating = 7;  // Engine.Actor.EPhysics

bool same_rotation(Rot3 a, Rot3 b) {
    return a.pitch == b.pitch && a.yaw == b.yaw && a.roll == b.roll;
}

struct MoveAxes {
    float v[3][3];

    explicit MoveAxes(Rot3 r) { rot_axes(r.pitch, r.yaw, r.roll, v[0], v[1], v[2]); }

    Vec3 transform(Vec3 p) const {
        return {v[0][0] * p.x + v[1][0] * p.y + v[2][0] * p.z,
                v[0][1] * p.x + v[1][1] * p.y + v[2][1] * p.z,
                v[0][2] * p.x + v[1][2] * p.y + v[2][2] * p.z};
    }

    Vec3 inverse_transform(Vec3 p) const {
        return {v[0][0] * p.x + v[0][1] * p.y + v[0][2] * p.z,
                v[1][0] * p.x + v[1][1] * p.y + v[1][2] * p.z,
                v[2][0] * p.x + v[2][1] * p.y + v[2][2] * p.z};
    }

    Vec3 axis(int32_t i) const { return {v[i][0], v[i][1], v[i][2]}; }
};

// The rotation of a matrix with these axes (0x00e3c7a0).
Rot3 rotation_of(Vec3 x, Vec3 y, Vec3 z) {
    constexpr float units = 65536.f / (2.f * 3.1415926535897932f);
    Rot3 out{ue_round(detmath::atan2(x.z, detmath::sqrt(x.x * x.x + x.y * x.y)) * units),
             ue_round(detmath::atan2(x.y, x.x) * units), 0};
    const Vec3 side = MoveAxes(out).axis(1);
    auto along = [&](Vec3 v) { return v.x * side.x + v.y * side.y + v.z * side.z; };
    out.roll = ue_round(detmath::atan2(along(z), along(y)) * units);
    return out;
}

// MirrorsEdge.exe RVA 0x00812050 (VA 0x00C12050), 00C127B3..00C127D6,
// 00C12A5E..00C12B39. Physics 7 and nonblocking hard attachments branch
// to the matrix product before the loose child's bIgnoreBaseRotation test.
Rot3 attachment_rotation(const MoveAxes& base, Rot3 relative, Rot3 current, bool ignore, bool mirrors_edge) {
    if (!mirrors_edge && ignore) return current;
    const MoveAxes axes(relative);
    return rotation_of(base.transform(axes.axis(0)), base.transform(axes.axis(1)), base.transform(axes.axis(2)));
}

// The same turn of an actor when the frame that carries it goes from one to the other.
Rot3 turned(Rot3 r, const MoveAxes& from, const MoveAxes& to) {
    const MoveAxes axes(r);
    return rotation_of(to.transform(from.inverse_transform(axes.axis(0))), to.transform(from.inverse_transform(axes.axis(1))),
                       to.transform(from.inverse_transform(axes.axis(2))));
}

// Property of a struct/class by name.
Property* prop_of(Struct* s, const char* name) {
    return s ? s->find_prop(names().make(name)) : nullptr;
}

Struct* struct_of(Property* p) { return prop_struct_type(p); }

int32_t elem_stride(Property* p) { return p ? prop_element_stride(p) : 0; }

uint8_t* field(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return nullptr;
    Property* p = o->cls->find_prop(names().make(name));
    return p ? o->props + p->offset : nullptr;
}

bool get_bool(Object* o, const char* name) {
    uint8_t* a = field(o, name);
    if (!a) return false;
    Property* p = o->cls->find_prop(names().make(name));
    return p && p->pk == PropKind::Bool ? bool_get(p, a) : false;
}

float get_float(Object* o, const char* name) {
    uint8_t* a = field(o, name);
    float v = 0;
    if (a) std::memcpy(&v, a, 4);
    return v;
}

void set_bool(Object* o, const char* name, bool v) {
    if (!o || !o->props || !o->cls) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}

void set_byte(Object* o, const char* name, uint8_t v) {
    if (uint8_t* a = field(o, name)) *a = v;
}

Name get_name(Object* o, const char* name) {
    uint8_t* a = field(o, name);
    Name n;
    if (a) std::memcpy(&n, a, sizeof n);
    return n;
}

Object* get_object(Object* o, const char* name) {
    uint8_t* a = field(o, name);
    Object* v = nullptr;
    if (a) std::memcpy(&v, a, sizeof v);
    return v;
}

std::vector<Object*> object_array(Object* o, const char* name) {
    std::vector<Object*> out;
    if (!o || !o->props || !o->cls) return out;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Array) return out;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        Object* v = nullptr;
        std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof v);
        if (v) out.push_back(v);
    }
    return out;
}

std::vector<Object*> object_array(Property* p, uint8_t* base) {
    std::vector<Object*> out;
    if (!p || p->pk != PropKind::Array || !base) return out;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(base + p->offset);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        Object* v = nullptr;
        std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof v);
        if (v) out.push_back(v);
    }
    return out;
}

// The action fields the per-tick playback reads by name. The class layout is
// immutable after linking; every value (position, rate, flags) stays live.
enum MOpField { MoPlayRate, MoPosition, MoBIsPlaying, MoBPaused, MoBReversePlayback,
                MoBLooping, MoBRewindOnPlay, MoBNoResetOnRewind, MoBRewindIfAlreadyPlaying, MoBForceStartPos,
                MoForceStartPosition, MoFieldCount };
struct MOpFields {
    Property* fields[MoFieldCount]{};
};
std::unordered_map<Class*, MOpFields> g_matinee_classes;
Class* g_matinee_last_class = nullptr;
const MOpFields* g_matinee_last_fields = nullptr;
struct MOpEntry {
    Class* cls = nullptr;
    const MOpFields* fields = nullptr;
};
MOpEntry g_matinee_cache[16];

uint64_t g_matinee_generation = 0;
void matinee_fields_reset();

const MOpFields& matinee_class(Class* cls) {
    // Same Class* address reuse as the Kismet table: drop stale bindings.
    if (g_matinee_generation != linker_generation()) matinee_fields_reset();
    if (cls == g_matinee_last_class && g_matinee_last_fields) return *g_matinee_last_fields;
    const uintptr_t key = reinterpret_cast<uintptr_t>(cls);
    MOpEntry& entry = g_matinee_cache[((key >> 4) ^ (key >> 12)) & 15];
    if (entry.cls == cls && entry.fields) {
        g_matinee_last_class = cls;
        g_matinee_last_fields = entry.fields;
        return *g_matinee_last_fields;
    }
    auto it = g_matinee_classes.find(cls);
    if (it == g_matinee_classes.end()) {
        static const char* const field_names[MoFieldCount] = {
            "PlayRate", "Position", "bIsPlaying", "bPaused", "bReversePlayback",
            "bLooping", "bRewindOnPlay", "bNoResetOnRewind", "bRewindIfAlreadyPlaying", "bForceStartPos",
            "ForceStartPosition"
        };
        MOpFields fields;
        auto& name_table = names();
        for (int i = 0; i < MoFieldCount; ++i)
            fields.fields[i] = cls->find_prop(name_table.make(field_names[i]));
        it = g_matinee_classes.emplace(cls, fields).first;
    }
    g_matinee_last_class = cls;
    g_matinee_last_fields = &it->second;  // unordered_map references survive rehash.
    entry = MOpEntry{cls, g_matinee_last_fields};
    return *g_matinee_last_fields;
}

void matinee_fields_reset() {
    g_matinee_last_class = nullptr;
    g_matinee_last_fields = nullptr;
    for (MOpEntry& e : g_matinee_cache) e = MOpEntry{};
    g_matinee_classes.clear();
    g_matinee_generation = linker_generation();
}

Property* mprop(Object* o, MOpField field) {
    return o && o->cls ? matinee_class(o->cls).fields[field] : nullptr;
}
// The fields of one action, looked up once for several reads.
const MOpFields* one_class(Object* o) { return !matinee_keys_slow && o && o->cls ? &matinee_class(o->cls) : nullptr; }
float mget_float(Object* o, MOpField field, const MOpFields* fields = nullptr) {
    Property* p = fields ? fields->fields[field] : mprop(o, field);
    float v = 0;
    if (p && o->props) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
bool mget_bool(Object* o, MOpField field, const MOpFields* fields = nullptr) {
    Property* p = fields ? fields->fields[field] : mprop(o, field);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}
void mset_bool(Object* o, MOpField field, bool v, const MOpFields* fields = nullptr) {
    Property* p = fields ? fields->fields[field] : mprop(o, field);
    if (p && p->pk == PropKind::Bool && o->props) bool_set(p, o->props + p->offset, v);
}
void mset_float(Object* o, MOpField field, float v, const MOpFields* fields = nullptr) {
    Property* p = fields ? fields->fields[field] : mprop(o, field);
    if (p && o->props) std::memcpy(o->props + p->offset, &v, 4);
}

// Bound track metadata readers: the Property* comes from TrackMeta, the value
// is read from the instance on every call.
uint8_t byte_at(Object* o, Property* p) { return p && o->props ? o->props[p->offset] : 0; }
float float_at(Object* o, Property* p) {
    float v = 0;
    if (p && o->props) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
bool bool_at(Object* o, Property* p) {
    return p && o->props && p->pk == PropKind::Bool ? bool_get(p, o->props + p->offset) : false;
}
Name name_at(Object* o, Property* p) {
    Name n;
    if (p && o->props) std::memcpy(&n, o->props + p->offset, sizeof n);
    return n;
}

// Track classes the per-tick evaluator dispatches on, resolved once per track.
enum TrackKind : uint8_t {
    TrackOther, TrackMove, TrackFloatProp, TrackVectorProp, TrackColorProp,
    TrackLinearColorProp, TrackVisibility, TrackEvent, TrackFocus, TrackFade,
    TrackFloatMaterial, TrackVectorMaterial, TrackFloatParticle, TrackToggle, TrackFace
};

uint8_t track_kind(const std::string& cls) {
    if (cls == "Engine.InterpTrackMove") return TrackMove;
    if (cls == "Engine.InterpTrackFloatProp") return TrackFloatProp;
    if (cls == "Engine.InterpTrackVectorProp") return TrackVectorProp;
    if (cls == "Engine.InterpTrackColorProp") return TrackColorProp;
    if (cls == "Engine.InterpTrackLinearColorProp") return TrackLinearColorProp;
    if (cls == "Engine.InterpTrackVisibility") return TrackVisibility;
    if (cls == "Engine.InterpTrackEvent") return TrackEvent;
    if (cls == "TdGame.TdInterpTrackDOFFocusDistance") return TrackFocus;
    if (cls == "Engine.InterpTrackFade") return TrackFade;
    if (cls == "Engine.InterpTrackFloatMaterialParam") return TrackFloatMaterial;
    if (cls == "Engine.InterpTrackVectorMaterialParam") return TrackVectorMaterial;
    if (cls == "Engine.InterpTrackFloatParticleParam") return TrackFloatParticle;
    if (cls == "Engine.InterpTrackToggle") return TrackToggle;
    return TrackOther;
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// Attributes the global find_prop/name-make counters to the Matinee update
// calls they happen inside. Counters only; a no-op unless profiling is on.
struct CountScope {
    uint64_t find0 = 0, name0 = 0;
    bool active = false;
    CountScope() {
        if (!perf::on) return;
        active = true;
        find0 = perf::rows[perf::kFindProp].calls;
        name0 = perf::rows[perf::kNameMake].calls;
    }
    ~CountScope() {
        if (!active) return;
        perf::rows[perf::kMatineeFind].calls += perf::rows[perf::kFindProp].calls - find0;
        perf::rows[perf::kMatineeName].calls += perf::rows[perf::kNameMake].calls - name0;
    }
};

int array_count(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return 0;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Array) return 0;
    auto* arr = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    return arr->data ? arr->num : 0;
}

std::string label(Object* o) {
    if (!o) return "None";
    std::string cls = o->cls ? o->cls->path() : "?";
    std::string name = o->name.none() ? std::string() : names().str(o->name);
    std::string out = name.empty() ? cls : cls + " " + name;
    if (o->package) out = o->package->name() + "." + out;
    return out;
}

}  // namespace

Matinee::Matinee(Linker& lk, Vm& vm, World& world, Kismet& kismet)
    : lk_(lk), vm_(vm), world_(world), kismet_(kismet) {
    matinee_fields_reset();
    interp_class_ = lk_.find_class("Engine.SeqAct_Interp");
    data_class_ = lk_.find_class("Engine.InterpData");
    group_class_ = lk_.find_class("Engine.InterpGroup");
    group_director_class_ = lk_.find_class("Engine.InterpGroupDirector");
}

Matinee::~Matinee() = default;

void Matinee::ensure_actor_fields() {
    if (actor_fields_bound_) return;
    actor_fields_bound_ = true;
    actor_class_ = world_.actor_class();
    rail_ride_class_ = lk_.find_class("AliceGame.RailRideActor");
    alice_pc_class_ = lk_.find_class("AliceGame.AlicePlayerController");
    if (!actor_class_) return;
    auto bind = [&](const char* name, PropKind kind) -> Property* {
        Property* p = actor_class_->find_prop(names().make(name));
        return p && p->pk == kind ? p : nullptr;
    };
    p_location_ = bind("Location", PropKind::Struct);
    p_rotation_ = bind("Rotation", PropKind::Struct);
    p_base_ = bind("Base", PropKind::Object);
    p_attached_ = bind("Attached", PropKind::Array);
    p_attached_stride_ = p_attached_ ? elem_stride(prop_inner(p_attached_)) : 0;
    p_base_skel_ = bind("BaseSkelComponent", PropKind::Component);
    if (!p_base_skel_) p_base_skel_ = bind("BaseSkelComponent", PropKind::Object);
    p_physics_ = bind("Physics", PropKind::Byte);
    p_velocity_ = bind("Velocity", PropKind::Struct);
    p_hard_attach_ = bind("bHardAttach", PropKind::Bool);
    p_block_actors_ = bind("bBlockActors", PropKind::Bool);
    p_rel_location_ = bind("RelativeLocation", PropKind::Struct);
    p_rel_rotation_ = bind("RelativeRotation", PropKind::Struct);
    p_ignore_base_rot_ = bind("bIgnoreBaseRotation", PropKind::Bool);
}

void Matinee::rebuild_base_children() {
    base_children_.clear();
    Class* last_cls = nullptr;
    bool last_is_actor = false;
    for (Object* child : world_.actors()) {
        if (!child || !child->props || !child->cls) continue;
        Object* b = nullptr;
        if (actor_class_ && p_base_) {
            if (child->cls != last_cls) {
                last_cls = child->cls;
                last_is_actor = child->is_a(actor_class_);
            }
            if (last_is_actor) {
                std::memcpy(&b, child->props + p_base_->offset, sizeof b);
            } else {
                b = world_.get_object(child, "Base");
            }
        } else {
            b = world_.get_object(child, "Base");
        }
        if (b) base_children_[b].push_back(child);
    }
}

void Matinee::base_changes(Object* actor, Object* from) {
    if (!base_followed_) return invalidate_base_cache();
    if (!base_cache_valid_) return;
    for (const auto& move : base_moves_)
        if (move.first == actor) return;  // still listed where it was
    // Past this a whole pass costs less than one search for each.
    if (base_moves_.size() == 64) return invalidate_base_cache();
    base_moves_.emplace_back(actor, from);
}

void Matinee::actor_listed(Object* actor, uint64_t revision) {
    if (!base_followed_ || !base_cache_valid_ || base_cache_rev_ + 1 != revision) return;
    base_cache_rev_ = revision;
    base_changes(actor, nullptr);
}

void Matinee::actor_unlisted(Object* actor, uint64_t revision) {
    if (!base_followed_ || !base_cache_valid_ || base_cache_rev_ + 1 != revision) return;
    base_cache_rev_ = revision;
    base_changes(actor, world_.get_object(actor, "Base"));
}

void Matinee::move_base_children() {
    const auto& actors = world_.actors();
    // From the end: what moves is mostly spawned, and joined the list late.
    const auto place = [&](const Object* actor) {
        size_t i = actors.size();
        while (i && actors[i - 1] != actor) --i;
        return i;  // 0 when it is gone
    };
    for (const auto& [actor, from] : base_moves_) {
        if (const auto row = from ? base_children_.find(from) : base_children_.end(); row != base_children_.end()) {
            auto& list = row->second;
            list.erase(std::remove(list.begin(), list.end(), actor), list.end());
            if (list.empty()) base_children_.erase(row);
        }
        // An actor that left may be freed: only the list says that it can be read.
        const size_t at = place(actor);
        if (!at || !actor->props || !actor->cls) continue;
        Object* base = world_.get_object(actor, "Base");
        if (!base) continue;
        auto& list = base_children_[base];
        list.insert(std::partition_point(list.begin(), list.end(), [&](const Object* o) { return place(o) < at; }), actor);
    }
#if ME_HOST_CHECKS
    base_check.moves += base_moves_.size();
#endif
    base_moves_.clear();
}

void Matinee::ensure_base_cache() {
    ensure_actor_fields();
    const int frame = world_.frame();
    const uint64_t rev = world_.actor_list_revision();
    const uint64_t vm_ops = vm_.stats().calls + vm_.stats().native_calls;
    // ME Actor.Base is script-const. World::set_object reports each
    // reassignment, and the actor list its spawns and arrivals.
    // Attached, physics and attachment flags are still read live.
    const bool constant = vm_.me_state && p_base_ && (p_base_->prop_flags & CPF_Const);
    if (base_cache_valid_ && base_cache_rev_ == rev) {
        if (constant) {
            if (!base_moves_.empty()) move_base_children();
#if ME_HOST_CHECKS
            if (base_check.on) {
                auto followed = std::move(base_children_);
                rebuild_base_children();
                ++base_check.reads;
                base_check.wrong += followed != base_children_;
                base_children_ = std::move(followed);
            }
#endif
            return;
        }
        if (frame > 0 && base_cache_frame_ == frame && base_cache_vm_ops_ == vm_ops) return;
    }
    rebuild_base_children();
#if ME_HOST_CHECKS
    ++base_check.rebuilds;
#endif
    base_moves_.clear();
    base_followed_ = constant && !base_list_slow;
    base_cache_frame_ = frame;
    base_cache_rev_ = rev;
    base_cache_vm_ops_ = vm_ops;
    base_cache_valid_ = true;
}

Vec3 Matinee::actor_loc(Object* actor) {
    ensure_actor_fields();
    if (actor && actor->props && actor_class_ && p_location_ && actor->is_a(actor_class_)) {
        Vec3 v{};
        std::memcpy(&v, actor->props + p_location_->offset, sizeof v);
        return v;
    }
    return world_.get_vec(actor, "Location");
}

Rot3 Matinee::actor_rot(Object* actor) {
    ensure_actor_fields();
    if (actor && actor->props && actor_class_ && p_rotation_ && actor->is_a(actor_class_)) {
        Rot3 v{};
        std::memcpy(&v, actor->props + p_rotation_->offset, sizeof v);
        return v;
    }
    return world_.get_rot(actor, "Rotation");
}

void Matinee::set_actor_loc(Object* actor, const Vec3& v) {
    ensure_actor_fields();
    if (actor && actor->props && actor_class_ && p_location_ && actor->is_a(actor_class_)) {
        std::memcpy(actor->props + p_location_->offset, &v, sizeof v);
        world_.stored(actor, p_location_);
        return;
    }
    world_.set_vec(actor, "Location", v);
}

void Matinee::set_actor_rot(Object* actor, const Rot3& r) {
    ensure_actor_fields();
    if (actor && actor->props && actor_class_ && p_rotation_ && actor->is_a(actor_class_)) {
        std::memcpy(actor->props + p_rotation_->offset, &r, sizeof r);
        world_.stored(actor, p_rotation_);
        return;
    }
    world_.set_rot(actor, "Rotation", r);
}

// RailRideActor's adjustment is applied to the sampled Matinee pose, not to
// the previous actor position. Seeks use the current offset without advancing
// either input integrator.
Vec3 Matinee::adjust_rail_move(Object* actor, Vec3 base, Rot3 rotation, float dt) {
    ensure_actor_fields();
    if (!rail_ride_class_ || !actor || !actor->is_a(rail_ride_class_) ||
        !world_.get_bool(actor, "bActived")) return base;
    auto* player = world_.local_player();
    auto* controller = player ? player->controller() : nullptr;
    if (!controller || !alice_pc_class_ || !controller->is_a(alice_pc_class_))
        return base;
    auto* input = world_.get_object(controller, "PlayerInput");
    const auto adjust = [&](const char* enabled, const char* axis, const char* speed,
                            const char* limit, const char* velocity, const char* offset) {
        float position = world_.get_float(actor, offset);
        if (world_.get_bool(actor, enabled) && dt > 0.f) {
            const float target = std::clamp(world_.get_float(input, axis), -1.f, 1.f) *
                world_.get_float(actor, speed);
            float current = world_.get_float(actor, velocity);
            current += (target - current) * std::clamp(world_.get_float(actor, "SmoothFactor"), 0.f, 1.f);
            const float bound = std::abs(world_.get_float(actor, limit));
            position = std::clamp(position + current * dt, -bound, bound);
            world_.set_float(actor, velocity, current);
            world_.set_float(actor, offset, position);
        }
        return position;
    };
    const float h = adjust("bHorizontalMovement", "RawJoyRight", "HorizontalSpeed",
                           "HorizontalLimit", "curHSpeed", "HorizontalOffset");
    const float v = adjust("bVerticalMovement", "RawJoyUp", "VerticalSpeed",
                           "VerticalLimit", "curVSpeed", "VerticalOffset");
    const Vec3 delta = MoveAxes(rotation).transform({0.f, h, v});
    return {base.x + delta.x, base.y + delta.y, base.z + delta.z};
}

// Matinee commits the track pose directly. Move its children from the old
// transform once, even when both Base and Attached describe the same link.
bool Matinee::move_based_actors(Object* base, Vec3 old_location, Rot3 old_rotation, bool push, bool* alone) {
    ensure_base_cache();
    bool asked = false;
    if (!mover_moves_slow) {
        // Most movers meet nobody and carry nobody.
        bool met = false;
        actor_refresh_collision_components(base);
        if (push && mover_check_encroachment(world_, base, old_location, old_rotation, &met)) {
            place(base, old_location, old_rotation);
            return false;
        }
        if (!met && p_attached_ && p_attached_stride_ > 0 && actor_class_ && base->is_a(actor_class_) &&
            reinterpret_cast<const ScriptArray*>(base->props + p_attached_->offset)->num <= 0 && !base_children_.count(base)) {
            if (alone) *alone = true;
            return true;
        }
        asked = true;
    }
    std::vector<Object*> visited{base};
    std::vector<MovedChild> moved;
    return move_children(base, old_location, old_rotation, push, visited, moved, asked);
}

// The part of UWorld::MoveActor (PC 0x00c12050) after the mover has its new pose. A child takes its own children
// along before the next one moves. False if the mover may not move: then all of them stand where they stood.
bool Matinee::move_children(Object* parent, Vec3 old_location, Rot3 old_rotation, bool push,
                            std::vector<Object*>& visited, std::vector<MovedChild>& moved, bool asked) {
    if (!asked) actor_refresh_collision_components(parent);
    if (!asked && push && mover_check_encroachment(world_, parent, old_location, old_rotation)) {
        place(parent, old_location, old_rotation);
        return false;
    }

    auto is_actor = [&](Object* o) { return o && o->props && o->cls && actor_class_ && o->is_a(actor_class_); };
    auto read_obj = [&](Object* o, Property* cached, const char* name) -> Object* {
        if (cached && is_actor(o)) {
            Object* v = nullptr;
            std::memcpy(&v, o->props + cached->offset, sizeof v);
            return v;
        }
        return world_.get_object(o, name);
    };
    auto read_bool = [&](Object* o, Property* cached, const char* name) -> bool {
        return cached && is_actor(o) ? bool_get(cached, o->props + cached->offset) : world_.get_bool(o, name);
    };
    auto read_byte = [&](Object* o, Property* cached, const char* name) -> uint8_t {
        return cached && is_actor(o) ? o->props[cached->offset] : world_.get_byte(o, name);
    };
    auto read_vec = [&](Object* o, Property* cached, const char* name) -> Vec3 {
        if (!cached || !is_actor(o)) return world_.get_vec(o, name);
        Vec3 v{};
        std::memcpy(&v, o->props + cached->offset, sizeof v);
        return v;
    };
    auto read_rot = [&](Object* o, Property* cached, const char* name) -> Rot3 {
        if (!cached || !is_actor(o)) return world_.get_rot(o, name);
        Rot3 v{};
        std::memcpy(&v, o->props + cached->offset, sizeof v);
        return v;
    };

    // The scripts of a push can change both lists.
    std::vector<Object*> children;
    auto list = [&](Object* child) {
        if (!child) return;
        Object* declared_base = read_obj(child, p_base_, "Base");
        if (!declared_base || declared_base == parent) children.push_back(child);
    };
    if (p_attached_ && p_attached_stride_ > 0 && is_actor(parent)) {
        const auto* att = reinterpret_cast<const ScriptArray*>(parent->props + p_attached_->offset);
        for (int32_t i = 0; att->data && i < att->num; ++i) {
            Object* child = nullptr;
            std::memcpy(&child, static_cast<const uint8_t*>(att->data) + size_t(i) * size_t(p_attached_stride_), sizeof child);
            list(child);
        }
    } else {
        for (Object* child : object_array(parent, "Attached")) list(child);
    }
    // A placed/scripted Base can be populated before Attached is rebuilt.
    if (const auto it = base_children_.find(parent); it != base_children_.end())
        children.insert(children.end(), it->second.begin(), it->second.end());
    if (children.empty()) return true;

    const size_t before = moved.size();
    const Vec3 origin = actor_loc(parent);
    const Rot3 parent_rot = actor_rot(parent);
    const MoveAxes axes(parent_rot);
    for (Object* child : children) {
        if (!world_.is_live(child) || !child->cls ||
            std::find(visited.begin(), visited.end(), child) != visited.end() ||
            read_obj(child, p_base_skel_, "BaseSkelComponent")) continue;
        const auto physics = read_byte(child, p_physics_, "Physics");
        const bool hard = read_bool(child, p_hard_attach_, "bHardAttach");
        const Vec3 pos = actor_loc(child);
        const Rot3 rot = actor_rot(child);
        bool stopped = false;
        // 00C127BD..00C127CB: a hard attachment that blocks actors is swept as the others.
        if (physics == PHYS_Walking && (!hard || read_bool(child, p_block_actors_, "bBlockActors")) &&
            lk_.profile() == GameProfile::MirrorsEdge &&
            child->is_a(world_.pawn_class()) && read_obj(child, p_base_, "Base") == parent) {
            visited.push_back(child);
            Vec3 delta{origin.x - old_location.x, origin.y - old_location.y, origin.z - old_location.z};
            // PC MoveActor 00C127D1..00C12A54. RelativeLocation is a
            // world offset. Only the change of basis rotates it.
            if (!read_bool(child, p_ignore_base_rot_, "bIgnoreBaseRotation") &&
                !same_rotation(parent_rot, old_rotation)) {
                const auto rel = read_vec(child, p_rel_location_, "RelativeLocation");
                const auto offset = axes.transform(MoveAxes(old_rotation).inverse_transform(rel));
                delta.x += offset.x - rel.x;
                delta.y += offset.y - rel.y;
                delta.z += offset.z - rel.z;
            }
            if (me_move_pawn(world_, child, delta, true)) {
                moved.push_back({child, pos, rot});
                move_children(child, pos, rot, false, visited, moved);
            }
        } else {
            if (physics != kPhysInterpolating && (!hard || read_bool(child, p_block_actors_, "bBlockActors"))) continue;
            visited.push_back(child);
            const Vec3 local = axes.transform(read_vec(child, p_rel_location_, "RelativeLocation"));
            set_actor_loc(child, {origin.x + local.x, origin.y + local.y, origin.z + local.z});
            const auto next = attachment_rotation(axes, read_rot(child, p_rel_rotation_, "RelativeRotation"), rot,
                                                  read_bool(child, p_ignore_base_rot_, "bIgnoreBaseRotation"),
                                                  lk_.profile() == GameProfile::MirrorsEdge);
            if (!same_rotation(next, rot)) set_actor_rot(child, next);
            const Rot3 wanted = actor_rot(child);
            // MovingBrush samples the live pose on its next sweep. Invalidate
            // the actor volume cache as well so overlap queries see that pose.
            if (vm_.me_state && !loose_old) vm_.me_state->rigid_bodies.moved(child, pos, rot);
            if (move_children(child, pos, rot, push, visited, moved)) moved.push_back({child, pos, rot});
            // 0x00c12b46: a child that is stopped holds its base only if it had to turn.
            else stopped = !same_rotation(wanted, rot);
        }
        if (push && (stopped || mover_caught_child(world_, parent, child))) {
            while (moved.size() > before) {
                const auto back = moved.back();
                moved.pop_back();
                if (world_.is_live(back.actor)) place(back.actor, back.location, back.rotation);
            }
            place(parent, old_location, old_rotation);
            return false;
        }
    }
    return true;
}

void Matinee::place(Object* actor, const Vec3& location, const Rot3& rotation) {
    set_actor_loc(actor, location);
    set_actor_rot(actor, rotation);
    actor_refresh_collision_components(actor);
}

// What a track moves from: a mover that is not a bone of a skeleton.
Object* Matinee::rigid_base(Object* actor) {
    if (lk_.profile() != GameProfile::MirrorsEdge) return nullptr;
    ensure_actor_fields();
    if (!actor || !actor->props || !actor->cls || !actor_class_ || !p_base_ || !p_base_skel_ ||
        !actor->is_a(actor_class_)) return nullptr;
    Object *base = nullptr, *bone = nullptr;
    std::memcpy(&base, actor->props + p_base_->offset, sizeof base);
    std::memcpy(&bone, actor->props + p_base_skel_->offset, sizeof bone);
    return base && !bone && world_.is_live(base) ? base : nullptr;
}

// The end of the PC update of a Matinee mover (0x00f04761). Its place on the
// base is stored again, or the next move of the base puts it back.
void Matinee::save_relative_pose(Object* actor) {
    auto* base = rigid_base(actor);
    if (!base) return;
    const MoveAxes axes(actor_rot(base));
    const Vec3 at = actor_loc(actor), from = actor_loc(base);
    const Vec3 location = axes.inverse_transform({at.x - from.x, at.y - from.y, at.z - from.z});
    const Rot3 rotation = turned(actor_rot(actor), axes, MoveAxes(Rot3{}));
    if (p_rel_location_) std::memcpy(actor->props + p_rel_location_->offset, &location, sizeof location);
    if (p_rel_rotation_) std::memcpy(actor->props + p_rel_rotation_->offset, &rotation, sizeof rotation);
}

// A relative track starts from a place on the base, not in the world. The PC
// stores it in the frame of the base (0x00e51ad0) and takes the base of this
// tick to read it (0x00e3ca00).
void Matinee::follow_base(const TrackInst& ti, Vec3& location, Rot3& rotation) {
    if (!ti.saved_base || rigid_base(ti.actor) != ti.saved_base) return;
    const Vec3 now = actor_loc(ti.saved_base), then = ti.saved_base_loc;
    const Rot3 turn = actor_rot(ti.saved_base);
    if (now.x == then.x && now.y == then.y && now.z == then.z && same_rotation(turn, ti.saved_base_rot)) return;
    const MoveAxes from(ti.saved_base_rot), to(turn);
    const Vec3 local = to.transform(from.inverse_transform(
        {location.x - then.x, location.y - then.y, location.z - then.z}));
    location = {now.x + local.x, now.y + local.y, now.z + local.z};
    if (!same_rotation(turn, ti.saved_base_rot)) rotation = turned(rotation, from, to);
}

// ME_CHECK_MOVER_MOVES: store the speed of a mover that is alone once more, and compare.
void Matinee::check_speed(Object* target, const Vec3& old, float dt) {
#if ME_HOST_CHECKS
    static struct Check {
        unsigned long long asked = 0, other = 0;
        bool on = std::getenv("ME_CHECK_MOVER_MOVES") != nullptr;
        ~Check() { if (on) std::fprintf(stderr, "ME_CHECK_MOVER_MOVES speeds=%llu other=%llu\n", asked, other); }
    } check;
    if (!check.on || lk_.profile() != GameProfile::MirrorsEdge || !p_velocity_ || !target || !target->props || !world_.is_live(target) || !target->is_a(actor_class_)) return;
    Vec3 kept, again;
    std::memcpy(&kept, target->props + p_velocity_->offset, sizeof kept);
    set_mover_velocity(target, old, actor_loc(target), dt);
    std::memcpy(&again, target->props + p_velocity_->offset, sizeof again);
    ++check.asked;
    check.other += std::memcmp(&kept, &again, sizeof kept) != 0;
#else
    (void)target, (void)old, (void)dt;
#endif
}

void Matinee::set_move_pose(Object* target, const Vec3* asked, const Rot3* rot, bool push, float dt) {
    const bool edge = lk_.profile() == GameProfile::MirrorsEdge;
    const Vec3* loc = asked;
    // Keep the legacy kinematic playback used by compatibility replays of
    // Alice. The start of a single level does not switch the retail profile on.
    if (!edge && !retail_extent_enabled()) {
        if (loc) set_actor_loc(target, *loc);
        if (rot) set_actor_rot(target, *rot);
        return;
    }
    const Vec3 old = actor_loc(target);
    const Rot3 old_rot = actor_rot(target);
    Vec3 step;
    if (edge && loc && dt > 0.f && world_.pawn_class() && target->is_a(world_.pawn_class()))
        step = me_track_step_of_a_clip(world_, target, old, *loc), loc = &step;
    // The scripts of a push read the speed that the track asks for (0x00f044a4).
    if (edge) set_mover_velocity(target, old, loc ? *loc : old, dt);
    if (loc) set_actor_loc(target, *loc);
    if (rot) set_actor_rot(target, *rot);
    // Alone: no script ran and nothing else moved, so the speed is the one stored above.
    bool alone = !mover_moves_slow;
    if ((loc && (loc->x != old.x || loc->y != old.y || loc->z != old.z)) ||
        (rot && !same_rotation(*rot, old_rot)))
        alone = false, move_based_actors(target, old, old_rot, push && edge, &alone);
    if (vm_.me_state && !loose_old) vm_.me_state->rigid_bodies.moved(target, old, old_rot);
    if (alone) check_speed(target, old, dt);
    else if (edge && world_.is_live(target)) set_mover_velocity(target, old, actor_loc(target), dt);
}

// AActor::physInterpolating (PC 0x00ef9870 with 0x00f04130). The scripts that jump off a mover add its Velocity.
void Matinee::set_mover_velocity(Object* actor, const Vec3& from, const Vec3& to, float dt) {
    if (!p_velocity_ || !actor || !actor->props || !actor->is_a(actor_class_)) return;
    const int frame = kismet_.frame();
    auto here = [&](size_t at) { return at < movers_.size() && movers_[at].actor == actor; };
    // The tracks run in the same order each tick.
    if (!here(mover_at_) && !here(++mover_at_)) {
        for (mover_at_ = 0; mover_at_ < movers_.size() && !here(mover_at_);) ++mover_at_;
        if (mover_at_ == movers_.size()) movers_.push_back({actor, from, frame - 1});
    }
    auto& mover = movers_[mover_at_];
    // A loop moves the actor twice in the tick in which it starts again.
    if (mover.frame != frame) mover.from = from;
    mover.frame = frame;
    if (dt <= 0.f) return;
    const float rate = 1.f / dt;
    const Vec3 velocity{(to.x - mover.from.x) * rate, (to.y - mover.from.y) * rate, (to.z - mover.from.z) * rate};
    std::memcpy(actor->props + p_velocity_->offset, &velocity, sizeof velocity);
}

void Matinee::rest_movers() {
    const int frame = kismet_.frame();
    size_t kept = 0;
    for (const auto& mover : movers_) {
        if (mover.frame == frame) {
            movers_[kept++] = mover;
            continue;
        }
        // 0x00ef98c5: no track moves it any more.
        if (!world_.is_live(mover.actor) || !p_velocity_ || !p_physics_ ||
            mover.actor->props[p_physics_->offset] != kPhysInterpolating) continue;
        std::memset(mover.actor->props + p_velocity_->offset, 0, sizeof(Vec3));
    }
    movers_.resize(kept);
    mover_at_ = 0;
}

// The rotation of the way from one place to another (0x00e4163f, 0x0116e670), without a roll.
Rot3 matinee_look_at(Vec3 from, Vec3 to) {
    const float way[3]{to.x - from.x, to.y - from.y, to.z - from.z};
    if (way[0] * way[0] + way[1] * way[1] + way[2] * way[2] < 1e-8f) return {};
    int32_t r[3];
    vector_to_rot(way, r);
    return {r[0], r[1], 0};
}

// The slerp of the PC (0x0116fc20) between two rotations (0x00e41080): the short way round, at an even speed.
Rot3 matinee_turn_between(Rot3 a, Rot3 b, float alpha) {
    MatineeTurn turn;
    return matinee_turn_between(turn, a, b, alpha);
}

Rot3 matinee_turn_between(MatineeTurn& kept, Rot3 a, Rot3 b, float alpha) {
    // Half a turn has two short ways. The PC takes the one that the last digit of its sine of 180 degrees gives: a
    // little more than zero (0x0116e630, in double). Ours, from an angle in float, is a little less.
    const auto quat = [](Rot3 r) {
        const UeMath& m = UeMath::get();
        const auto sine = [&](int32_t angle) { return (angle >> 2 & 0x3FFF) == 0x2000 ? 1.2246468e-16f : m.sin_u(angle); };
        return quat_from_sines({sine(r.pitch), sine(r.yaw), sine(r.roll)},
                               {sine(r.pitch + 0x4000), sine(r.yaw + 0x4000), sine(r.roll + 0x4000)});
    };
    // Every digit counts: a whole turn more gives the same place and other sines of 180 degrees.
    const auto same = [](Rot3 x, Rot3 y) { return x.pitch == y.pitch && x.yaw == y.yaw && x.roll == y.roll; };
    if (!kept.made || !same(kept.a, a) || !same(kept.b, b)) {
        const Quat p = quat(a), q = quat(b);
        kept = {true, a, b, {p.x, p.y, p.z, p.w}, {q.x, q.y, q.z, q.w}};
        kept.dot = p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w;
        const float size = std::min(std::fabs(kept.dot), 1.f);
        if (size < .9999f) kept.angle = detmath::acos(size), kept.over = 1.f / detmath::sin(kept.angle);
    }
    const Quat from{kept.from[0], kept.from[1], kept.from[2], kept.from[3]}, to{kept.to[0], kept.to[1], kept.to[2], kept.to[3]};
    float u = 1.f - alpha, v = alpha;
    if (std::min(std::fabs(kept.dot), 1.f) < .9999f) {
        u = detmath::sin(u * kept.angle) * kept.over;
        v = detmath::sin(v * kept.angle) * kept.over;
    }
    if (kept.dot < 0.f) v = -v;
    const Quat q{from.x * u + to.x * v, from.y * u + to.y * v, from.z * u + to.z * v, from.w * u + to.w * v};
    // The axes of 0x004814e0.
    const float x = 2.f * q.x, y = 2.f * q.y, z = 2.f * q.z;
    return rotation_of({1.f - (q.y * y + q.z * z), q.x * y + q.w * z, q.x * z - q.w * y},
                       {q.x * y - q.w * z, 1.f - (q.x * x + q.z * z), q.y * z + q.w * x},
                       {q.x * z + q.w * y, q.y * z - q.w * x, 1.f - (q.x * x + q.y * y)});
}

// A place that a track gives in the frame of its start (0x00e41340). `first` is the key that the start stands for.
// The PC also puts the whole turns of the key back (0x00e413de): the same rotation, so ours leaves them.
MatineePlace matinee_place_from_start(const MatineePlace& key, const MatineePlace& start, const MatineePlace& first) {
    const MoveAxes to(start.rot), from(first.rot);
    const Vec3 local = from.inverse_transform({key.loc.x - first.loc.x, key.loc.y - first.loc.y, key.loc.z - first.loc.z});
    MatineePlace out;
    out.loc = {start.loc.x + to.v[0][0] * local.x + to.v[1][0] * local.y + to.v[2][0] * local.z,
               start.loc.y + to.v[0][1] * local.x + to.v[1][1] * local.y + to.v[2][1] * local.z,
               start.loc.z + to.v[0][2] * local.x + to.v[1][2] * local.y + to.v[2][2] * local.z};
    // Two turns need no matrix: none since the first key, and a start that has a yaw alone.
    if (same_rotation(key.rot, first.rot)) out.rot = start.rot;
    else if (same_rotation(first.rot, {}) && ((start.rot.pitch | start.rot.roll) & 0xFFFF) == 0)
        out.rot = {key.rot.pitch + start.rot.pitch, key.rot.yaw + start.rot.yaw, key.rot.roll + start.rot.roll};
    else out.rot = turned(key.rot, from, to);
    return out;
}

// ---------------------------------------------------------------------------
// Small helpers shared with the track evaluation
// ---------------------------------------------------------------------------
Matinee::CurveRef Matinee::curve(Object* owner, const char* struct_prop) const {
    CurveRef c;
    if (!owner || !owner->props || !owner->cls) return c;
    Property* sp = owner->cls->find_prop(names().make(struct_prop));
    if (!sp || sp->pk != PropKind::Struct) return c;
    Struct* st = struct_of(sp);
    if (!st) return c;
    c.base = owner->props + sp->offset;
    c.points = prop_of(st, "Points");
    c.inner = prop_inner(c.points);
    c.point = struct_of(c.inner);
    if (!c.point) return c;
    c.in = prop_of(c.point, "InVal");
    c.out = prop_of(c.point, "OutVal");
    c.arrive = prop_of(c.point, "ArriveTangent");
    c.leave = prop_of(c.point, "LeaveTangent");
    c.mode = prop_of(c.point, "InterpMode");
    c.stride = elem_stride(c.inner);
    if (c.out && c.out->pk == PropKind::Struct) {
        Struct* os = struct_of(c.out);
        c.out_x = prop_of(os, "X");
        c.out_y = prop_of(os, "Y");
        c.out_z = prop_of(os, "Z");
        c.out_w = prop_of(os, "W");
        if (!c.out_x) {  // FColor / FLinearColor names
            c.out_x = prop_of(os, "R");
            c.out_y = prop_of(os, "G");
            c.out_z = prop_of(os, "B");
            c.out_w = prop_of(os, "A");
        }
    }
    return c;
}

namespace {

// Hermite segment with the stored tangents, exactly the basis the recompiled
// FInterpCurvePoint::Eval uses (segment length scales the tangents).
float cubic(float v0, float v1, float m0, float m1, float alpha) {
    const float a2 = alpha * alpha;
    const float a3 = a2 * alpha;
    return (2.f * a3 - 3.f * a2 + 1.f) * v0 + (a3 - 2.f * a2 + alpha) * m0 +
           (-2.f * a3 + 3.f * a2) * v1 + (a3 - a2) * m1;
}

// ME_CHECK_MATINEE_KEYS: search from the first key again, and make each turn again.
#if ME_HOST_CHECKS
struct KeyAudit {
    unsigned long long asked = 0, wrong = 0, turns = 0, other = 0;
    bool on = std::getenv("ME_CHECK_MATINEE_KEYS") != nullptr;
    ~KeyAudit() {
        if (on) std::fprintf(stderr, "ME_CHECK_MATINEE_KEYS searches=%llu wrong=%llu turns=%llu wrong=%llu\n", asked, wrong, turns, other);
    }
} key_audit;
#endif
template <class At>
void check_key_place(int32_t found, int32_t n, float time, bool curve, const At& at) {
#if ME_HOST_CHECKS
    if (!key_audit.on) return;
    int32_t from_first = 0;
    if (time <= at(0)) from_first = -1;
    else if (curve && time >= at(n - 1)) from_first = n - 1;
    else while (from_first + 1 < n && (curve ? at(from_first + 1) <= time : !(time < at(from_first + 1)))) ++from_first;
    ++key_audit.asked;
    key_audit.wrong += found != from_first;
#else
    (void)found, (void)n, (void)time, (void)curve, (void)at;
#endif
}

}  // namespace

float Matinee::eval_curve(const CurveRef& c, float in_val, float tension) const {
    (void)tension;
    if (!c.valid()) return 0.f;
    auto* arr = reinterpret_cast<ScriptArray*>(c.base + c.points->offset);
    if (!arr->data || arr->num <= 0) return 0.f;
    auto elem = [&](int32_t i) {
        return static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(c.stride);
    };
    auto in_at = [&](int32_t i) {
        float v = 0;
        std::memcpy(&v, elem(i) + c.in->offset, 4);
        return v;
    };
    auto out_at = [&](int32_t i) {
        float v = 0;
        std::memcpy(&v, elem(i) + c.out->offset, 4);
        return v;
    };
    int32_t seg = 0;
    if (matinee_keys_slow) {
        if (in_val <= in_at(0)) return out_at(0);
        if (in_val >= in_at(arr->num - 1)) return out_at(arr->num - 1);
        while (seg + 1 < arr->num && in_at(seg + 1) <= in_val) ++seg;
    } else {
        seg = c.place.find(arr->data, arr->num, in_val, true, in_at);
        check_key_place(seg, arr->num, in_val, true, in_at);
        if (seg < 0) return out_at(0);
    }
    if (seg + 1 >= arr->num) return out_at(arr->num - 1);
    const float t0 = in_at(seg), t1 = in_at(seg + 1);
    const float span = t1 - t0;
    if (span <= 1e-6f) return out_at(seg);
    const float alpha = (in_val - t0) / span;
    const uint8_t mode = c.mode ? *(elem(seg) + c.mode->offset) : 0;
    if (mode == 2) return out_at(seg);  // CIM_Constant
    const float v0 = out_at(seg), v1 = out_at(seg + 1);
    if (mode == 0) return v0 + (v1 - v0) * alpha;  // CIM_Linear
    float m0 = 0, m1 = 0;
    if (c.leave) std::memcpy(&m0, elem(seg) + c.leave->offset, 4);
    if (c.arrive) std::memcpy(&m1, elem(seg + 1) + c.arrive->offset, 4);
    return cubic(v0, v1, m0 * span, m1 * span, alpha);
}

Vec3 Matinee::eval_curve_vec(const CurveRef& c, float in_val, float tension) const {
    (void)tension;
    Vec3 out{};
    if (!c.valid()) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(c.base + c.points->offset);
    if (!arr->data || arr->num <= 0) return out;
    auto elem = [&](int32_t i) {
        return static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(c.stride);
    };
    auto in_at = [&](int32_t i) {
        float v = 0;
        std::memcpy(&v, elem(i) + c.in->offset, 4);
        return v;
    };
    auto comp = [&](int32_t i, Property* p) {
        float v = 0;
        if (p) std::memcpy(&v, elem(i) + c.out->offset + p->offset, 4);
        return v;
    };
    auto out_at = [&](int32_t i) {
        return Vec3{comp(i, c.out_x), comp(i, c.out_y), comp(i, c.out_z)};
    };
    int32_t seg = 0;
    if (matinee_keys_slow) {
        if (in_val <= in_at(0)) return out_at(0);
        if (in_val >= in_at(arr->num - 1)) return out_at(arr->num - 1);
        while (seg + 1 < arr->num && in_at(seg + 1) <= in_val) ++seg;
    } else {
        seg = c.place.find(arr->data, arr->num, in_val, true, in_at);
        check_key_place(seg, arr->num, in_val, true, in_at);
        if (seg < 0) return out_at(0);
    }
    if (seg + 1 >= arr->num) return out_at(arr->num - 1);
    const float t0 = in_at(seg), t1 = in_at(seg + 1);
    const float span = t1 - t0;
    if (span <= 1e-6f) return out_at(seg);
    const float alpha = (in_val - t0) / span;
    const uint8_t mode = c.mode ? *(elem(seg) + c.mode->offset) : 0;
    const Vec3 v0 = out_at(seg), v1 = out_at(seg + 1);
    if (mode == 2) return v0;
    if (mode == 0) return Vec3{v0.x + (v1.x - v0.x) * alpha, v0.y + (v1.y - v0.y) * alpha,
                               v0.z + (v1.z - v0.z) * alpha};
    auto tangent = [&](int32_t i, Property* p) {
        Vec3 t{};
        if (p && p->pk == PropKind::Struct) {
            std::memcpy(&t.x, elem(i) + p->offset + c.out_x->offset, 4);
            std::memcpy(&t.y, elem(i) + p->offset + c.out_y->offset, 4);
            std::memcpy(&t.z, elem(i) + p->offset + c.out_z->offset, 4);
        }
        return t;
    };
    const Vec3 m0 = tangent(seg, c.leave);
    const Vec3 m1 = tangent(seg + 1, c.arrive);
    return Vec3{cubic(v0.x, v1.x, m0.x * span, m1.x * span, alpha),
                cubic(v0.y, v1.y, m0.y * span, m1.y * span, alpha),
                cubic(v0.z, v1.z, m0.z * span, m1.z * span, alpha)};
}

float Matinee::eval_float_curve(Object* owner, const char* struct_prop, float in_val) const {
    return eval_curve(curve(owner, struct_prop), in_val, 0.f);
}

Vec3 Matinee::eval_vector_curve(Object* owner, const char* struct_prop, float in_val) const {
    return eval_curve_vec(curve(owner, struct_prop), in_val, 0.f);
}

// ---------------------------------------------------------------------------
// Discovery
// ---------------------------------------------------------------------------
Object* Matinee::resolve_data(Object* op) const {
    if (!op || !data_class_) return nullptr;
    if (Object* d = get_object(op, "InterpData"))
        if (d->is_a(data_class_)) return d;
    // The cooked level stores the InterpData either directly in the "Data"
    // variable link or as the ObjValue of a SeqVar_InterpData.
    Property* p = op->cls ? op->cls->find_prop(names().make("VariableLinks")) : nullptr;
    if (!p || p->pk != PropKind::Array) return nullptr;
    Property* inner = prop_inner(p);
    Struct* ls = struct_of(inner);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        for (Object* v : object_array(prop_of(ls, "LinkedVariables"), e)) {
            if (v->is_a(data_class_)) return v;
            if (Object* ov = get_object(v, "ObjValue"))
                if (ov->is_a(data_class_)) return ov;
        }
    }
    return nullptr;
}

void Matinee::bind_group_actors(Object* op, Object* data, Play* play) const {
    std::map<std::string, Object*> bindings;
    const bool me = lk_.profile() == GameProfile::MirrorsEdge;
    const auto participants = me ? me_group_actors(op) : MeGroupActors{};
    Property* p = !me && op->cls ? op->cls->find_prop(names().make("VariableLinks")) : nullptr;
    if (p && p->pk == PropKind::Array) {
        Property* inner = prop_inner(p);
        Struct* ls = struct_of(inner);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
            uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
            Property* dp = prop_of(ls, "LinkDesc");
            std::string desc = dp ? str_get(*reinterpret_cast<ScriptArray*>(e + dp->offset)) : "";
            if (desc.empty()) continue;
            for (Object* v : object_array(prop_of(ls, "LinkedVariables"), e)) {
                if (!v) continue;
                if (v->is_a(data_class_)) continue;
                Object* actor = nullptr;
                if (world_.chapter_arrival() >= 0) {
                    // Matinee takes actors from the connector, not from the
                    // SeqVar object itself. PlayerPawn.GetObjectValue resolves
                    // the current pawn through the cooked lookup, even after
                    // SwitchLand replaced the original pawn.
                    actor = v->is_a(world_.actor_class()) ? v : kismet_.var_object(v);
                    if (actor && actor->is_a(world_.actor_class()))
                        bindings[lower(desc)] = actor;
                } else {
                    actor = v;
                    if (Object* ov = get_object(v, "ObjValue")) actor = ov;
                    if (actor) bindings[lower(desc)] = actor;
                }
            }
        }
    }
    // InterpGroups order defines the group instances; a group's own actor
    // info (newer builds) wins over the op's named variable link.
    play->groups.clear();
    play->group_index.clear();
    play->group_by_name.clear();
    for (Object* g : object_array(data, "InterpGroups")) {
        GroupInst gi;
        gi.group = g;
        gi.name = names().str(get_name(g, "GroupName"));
        gi.director = group_director_class_ && g->is_a(group_director_class_);
        const auto actors = participants.find(lower(gi.name));
        if (actors != participants.end()) gi.actor = actors->second.front();
        else if (auto it = bindings.find(lower(gi.name)); it != bindings.end()) gi.actor = it->second;
        play->group_index[lower(gi.name)] = play->groups.size();
        play->group_by_name[name_key(names().make(gi.name))] = int32_t(play->groups.size());
        play->groups.push_back(std::move(gi));
        if (actors != participants.end()) {
            for (size_t i = 1; i < actors->second.size(); ++i) {
                GroupInst extra;
                extra.group = g;
                extra.name = names().str(get_name(g, "GroupName"));
                extra.actor = actors->second[i];
                extra.secondary = true;
                play->groups.push_back(std::move(extra));
            }
        }
    }
}

void Matinee::skeletal_targets(Object* op, std::vector<SkeletalTarget>& targets) const {
    auto* skeletal = lk_.find_class("Engine.SkeletalMeshActor");
    auto* data = skeletal ? resolve_data(op) : nullptr;
    if (!data) return;
    Play binding;
    bind_group_actors(op, data, &binding);
    for (const auto& group : binding.groups) {
        if (!group.actor || !group.actor->is_a(skeletal)) continue;
        for (auto* track : object_array(group.group, "InterpTracks")) {
            if (!track->cls || get_bool(track, "bDisableTrack")) continue;
            const auto cls = track->cls->path();
            const bool move = cls == "Engine.InterpTrackMove";
            if (move || (cls == "Engine.InterpTrackAnimControl" && array_count(track, "AnimSeqs")))
                targets.push_back({op, group.group, group.actor, track, move});
        }
    }
}

std::vector<Matinee::SkeletalTarget> Matinee::skeletal_targets(const std::string& level) const {
    std::vector<SkeletalTarget> targets;
    if (!interp_class_) return targets;
    for (size_t i = 0; i < lk_.packages().size(); ++i) {
        const auto& package = *lk_.packages()[i];
        if (package.name() != level) continue;
        // A large level has thousands of objects and a few of these actions. The class of each stands in the
        // table of the package, so the others are not read from memory.
        enum Answer : uint8_t { Unknown, No, Yes };
        std::vector<uint8_t> imported(package.imports().size(), Unknown);
        const auto& objects = lk_.package_exports(i);
        for (size_t at = 0; at < objects.size(); ++at) {
            auto* op = objects[at];
            const int64_t cls = at < package.exports().size() ? package.exports()[at].class_index : 0;
            uint8_t* known = cls < 0 && size_t(-cls) <= imported.size() ? &imported[size_t(-cls) - 1] : nullptr;
            if (!op || (known && *known == No)) continue;
            const bool action = op->is_a(interp_class_);
            if (known && op->cls) *known = action ? Yes : No;
            if (action && op->props) skeletal_targets(op, targets);
        }
    }
    return targets;
}

std::vector<Object*> Matinee::bind_anim_controls(Object* actor) {
    std::vector<Object*> tracks;
    if (!actor || !actor->package) return tracks;
    for (const auto& target : skeletal_targets(actor->package->name()))
        if (target.actor == actor && !target.movement) tracks.push_back(target.track);
    if (!tracks.empty()) register_anim_channel(actor);
    return tracks;
}

Object* Matinee::anim_control(Object* actor, float& position) const {
    const auto channel = anim_channels_.find(actor);
    if (channel == anim_channels_.end()) return nullptr;
    const auto play = plays_.find(channel->second.op);
    if (play == plays_.end()) return nullptr;
    // Keep the last frame through the Kismet handoff to the next sequence.
    position = play->second.position;
    return channel->second.track;
}

float Matinee::compute_length(Object* data) const {
    float len = get_float(data, "InterpLength");
    if (len > 0.f) return len;
    // Fallback for hand-built data: the last key of every track.
    float max = 0.f;
    for (Object* g : object_array(data, "InterpGroups"))
        for (Object* t : object_array(g, "InterpTracks")) {
            if (!t || !t->cls) continue;
            const std::string cls = t->cls->path();
            auto curve_max = [&](const char* name) {
                CurveRef c = curve(t, name);
                if (!c.valid()) return;
                auto* arr = reinterpret_cast<ScriptArray*>(c.base + c.points->offset);
                if (arr->data && arr->num > 0) {
                    float v = 0;
                    std::memcpy(&v, static_cast<uint8_t*>(arr->data) +
                                       size_t(arr->num - 1) * size_t(c.stride) + c.in->offset, 4);
                    if (v > max) max = v;
                }
            };
            if (cls == "Engine.InterpTrackMove") {
                curve_max("PosTrack");
                curve_max("EulerTrack");
            } else if (cls == "Engine.InterpTrackFloatProp" || cls == "Engine.InterpTrackFade" ||
                       cls == "Engine.InterpTrackSlomo" || cls == "Engine.InterpTrackColorScale")
                curve_max("FloatTrack");
            else if (cls == "Engine.InterpTrackVectorProp" || cls == "Engine.InterpTrackColorProp")
                curve_max("VectorTrack");
            else if (cls == "Engine.InterpTrackLinearColorProp") curve_max("LinearColorTrack");
            else {
                for (const char* arr_name : {"AnimSeqs", "Sounds", "EventTrack", "CutTrack",
                                             "VisibilityTrack", "ToggleTrack", "TrackKeys",
                                             "FaceFXAnims"}) {
                    Property* ap = t->cls->find_prop(names().make(arr_name));
                    if (!ap || ap->pk != PropKind::Array) continue;
                    Property* ai = prop_inner(ap);
                    Struct* as = struct_of(ai);
                    const int32_t es = ai ? prop_element_stride(ai) : 0;
                    auto* arr = reinterpret_cast<ScriptArray*>(t->props + ap->offset);
                    Property* tp = as ? as->find_prop(names().make("Time")) : nullptr;
                    if (!tp) tp = as ? as->find_prop(names().make("StartTime")) : nullptr;
                    for (int32_t i = 0; arr->data && es > 0 && tp && i < arr->num; ++i) {
                        float v = 0;
                        std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es) +
                                           tp->offset, 4);
                        if (v > max) max = v;
                    }
                }
            }
        }
    return max;
}

void Matinee::count_track(const std::string& cls) { ++track_classes_[cls]; }

void Matinee::init_play(Object* op, Play* play) {
    if (!play || play->initialized) return;
    play->op = op;
    play->data = resolve_data(op);
    play->looping = get_bool(op, "bLooping");
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        play->position = mget_float(op, MoPosition);
        play->reverse = mget_bool(op, MoBReversePlayback);
    }
    play->length = play->data ? compute_length(play->data) : 0.f;
    if (play->data) bind_group_actors(op, play->data, play);
    for (GroupInst& gi : play->groups) {
        for (Object* g : object_array(gi.group, "InterpTracks")) {
            TrackInst ti;
            ti.track = g;
            ti.actor = gi.actor;
            ti.cls = g->cls ? g->cls->path() : "?";
            ti.kind = track_kind(ti.cls);
            const std::string& cls = ti.cls;
            // Each further actor of a group gets the tracks that change an actor. Its events and sounds come once.
            if (gi.secondary && (ti.kind == TrackEvent || ti.kind == TrackFocus || ti.kind == TrackFade ||
                                 (ti.kind == TrackOther && cls != "Engine.InterpTrackAnimControl" && cls != "Engine.InterpTrackFaceFX"))) continue;
            // A track with no keys does nothing on every tick; drop it so a
            // looping Matinee costs no per-frame work (the level's ambient
            // Matinees have empty movement and event tracks).
            auto curve_has_keys = [&](const char* name) {
                CurveRef c = curve(g, name);
                if (!c.valid()) return false;
                auto* arr = reinterpret_cast<ScriptArray*>(c.base + c.points->offset);
                return arr->data && arr->num > 0;
            };
            if (cls == "Engine.InterpTrackMove") {
                if (!curve_has_keys("PosTrack") && !curve_has_keys("EulerTrack")) continue;
            } else if (cls == "Engine.InterpTrackFloatProp" || cls == "Engine.InterpTrackFade" ||
                       cls == "Engine.InterpTrackSlomo" || cls == "Engine.InterpTrackColorScale") {
                if (!curve_has_keys("FloatTrack")) continue;
            } else if (cls == "Engine.InterpTrackVectorProp" || cls == "Engine.InterpTrackColorProp") {
                if (!curve_has_keys("VectorTrack")) continue;
            } else if (cls == "Engine.InterpTrackLinearColorProp") {
                if (!curve_has_keys("LinearColorTrack")) continue;
            } else if (ti.kind == TrackFloatMaterial || ti.kind == TrackFloatParticle) {
                if (!curve_has_keys("FloatTrack")) continue;
            } else if (ti.kind == TrackVectorMaterial) {
                if (!curve_has_keys("VectorTrack")) continue;
            } else if (cls == "Engine.InterpTrackEvent") {
                if (array_count(g, "EventTrack") == 0) continue;
            } else if (cls == "Engine.InterpTrackVisibility") {
                if (array_count(g, "VisibilityTrack") == 0) continue;
            }
            count_track(ti.cls);
            if (cls == "Engine.InterpTrackMove" || cls == "Engine.InterpTrackFloatProp" ||
                cls == "Engine.InterpTrackVectorProp" || cls == "Engine.InterpTrackColorProp" ||
                cls == "Engine.InterpTrackLinearColorProp" || cls == "Engine.InterpTrackVisibility" ||
                cls == "Engine.InterpTrackEvent") {
                save_actor(nullptr, &ti);
                if (cls == "Engine.InterpTrackFloatProp" ||
                    cls == "Engine.InterpTrackVectorProp" ||
                    cls == "Engine.InterpTrackColorProp" ||
                    cls == "Engine.InterpTrackLinearColorProp") {
                    ti.prop_name = names().str(get_name(g, "PropertyName"));
                    bind_track_property(&ti);
                    if (!ti.prop_name.empty() && !ti.prop) {
                        note("matinee-prop:" + cls + ":" + ti.prop_name,
                             "Matinee: property track " + cls + " names \"" + ti.prop_name +
                                 "\", which the bound actor does not have; the track is dropped");
                        divergences_["property track missing property"]++;
                    }
                }
                save_track_property(&ti);
                bind_track_meta(&ti);
                save_move_reference(&ti, get_float(op, "Position"));
                gi.tracks.push_back(std::move(ti));
            } else if (ti.kind == TrackFocus) {  // it drives the display of the player, whoever is in the group
                bind_track_meta(&ti);
                gi.tracks.push_back(std::move(ti));
            } else if (cls == "Engine.InterpTrackDirector") {
                if (gi.director && !play->director && array_count(g, "CutTrack") > 0)
                    play->director = g;
                note("matinee-director",
                     "Matinee: Director cuts guide streaming and the live camera without "
                     "interpolating camera blends");
                divergences_["director camera blends"]++;
            } else if (ti.kind == TrackFloatMaterial || ti.kind == TrackVectorMaterial || ti.kind == TrackFloatParticle) {
                bind_track_meta(&ti);
                gi.tracks.push_back(std::move(ti));
            } else if (ti.kind == TrackFade) {  // the actor of the group of a director is the controller of the player
                if (!gi.director) continue;
                ti.actor = nullptr;
                bind_track_meta(&ti);
                gi.tracks.push_back(std::move(ti));
            } else if (cls == "Engine.InterpTrackSound") {
                if (array_count(g, "Sounds") > 0)
                    play->sounds.push_back({g, false, 0, size_t(&gi - play->groups.data())});
            } else if (!kMatineeConsumesAnimControl && cls == "Engine.InterpTrackAnimControl") {
                if (anim_channels_.count(gi.actor)) {
                    if (!get_bool(g, "bDisableTrack") && array_count(g, "AnimSeqs"))
                        gi.anim_control = g;
                    continue;
                }
                note("matinee-anim",
                     "Matinee: InterpTrackAnimControl drives the skeletal animation system, which is "
                     "not simulated; its slots and sequences are counted and dropped");
                divergences_["anim control"]++;
            } else if (cls == "Engine.InterpTrackFaceFX" && lk_.profile() == GameProfile::MirrorsEdge) {
                // 0x00e3d5b0. Only this class of actor has a face for a track, vtable slots 0x26c to 0x278.
                if (!ti.actor || !ti.actor->is_a(lk_.find_class("Engine.SkeletalMeshActor"))) continue;
                ti.kind = TrackFace;
                ti.face_last = play->position;
                bind_track_meta(&ti);
                auto& faces = animtree_faces(lk_);
                auto* component = world_.get_object(ti.actor, "SkeletalMeshComponent");
                if (auto* asset = apt::property(me_cast_mesh(component), "FaceFXAsset").object())
                    for (Object* set : object_array(g, "FaceFXAnimSets")) faces.mount(asset, set);
                gi.tracks.push_back(std::move(ti));
            } else if (cls == "Engine.InterpTrackFaceFX") {
                if (array_count(g, "FaceFXSeqs") > 0) play->sounds.push_back({g, true});
                note("matinee-facefx",
                     "Matinee: Director dialogue uses the paired SoundCue keys without facial morphs");
                divergences_["FaceFX"]++;
            } else if (cls == "Engine.InterpTrackParticleReplay" ||
                       cls == "Engine.InterpTrackEventPPEffect") {
                note("matinee-particles:" + cls,
                     "Matinee: " + cls + " needs the particle system; its keys are counted and dropped");
                divergences_["particles/PP effects"]++;
            } else if (cls == "Engine.InterpTrackToggle") {
                if (array_count(g, "ToggleTrack") == 0) continue;
                if (lk_.profile() == GameProfile::MirrorsEdge && world_.get_object(ti.actor, "ParticleSystemComponent")) {
                    bind_track_meta(&ti);
                    gi.tracks.push_back(std::move(ti));
                    continue;
                }
                note("matinee-toggle", "Matinee: InterpTrackToggle of an actor without particles is counted and dropped");
                divergences_["toggle tracks"]++;
            } else {
                note("matinee-track:" + cls,
                     "Matinee: track " + cls + " is not simulated; its keys are counted and dropped");
                divergences_["other tracks"]++;
            }
        }
    }
    // v536 also uses short actor Matinees (door hits and hatch squeaks).
    // Keep those positional, leaving looping ambience to the ambient path.
    if (play->looping || (!play->director && lk_.profile() != GameProfile::MirrorsEdge))
        play->sounds.clear();
    play->initialized = true;
}

void Matinee::save_actor(GroupInst* gi, TrackInst* ti) {
    Object* actor = ti ? ti->actor : (gi ? gi->actor : nullptr);
    if (!actor) return;
    if (ti) {
        if (ti->saved) return;
        ti->saved = true;
        ti->saved_loc = world_.get_vec(actor, "Location");
        ti->saved_rot = world_.get_rot(actor, "Rotation");
        ti->saved_base = ti->kind == TrackMove ? rigid_base(actor) : nullptr;
        if (ti->saved_base) {
            ti->saved_base_loc = actor_loc(ti->saved_base);
            ti->saved_base_rot = actor_rot(ti->saved_base);
        }
        Property* pp = actor->cls ? actor->cls->find_prop(names().make("Physics")) : nullptr;
        ti->saved_physics = pp && actor->props ? actor->props[pp->offset] : 0;
        Property* hp = actor->cls ? actor->cls->find_prop(names().make("bHidden")) : nullptr;
        ti->saved_hidden = hp && actor->props ? bool_get(hp, actor->props + hp->offset) : false;
    }
    (void)gi;
}

Object* Matinee::player_display() const {
    auto* player = world_.local_player();
    auto* hud = player ? world_.get_object(player->controller(), "myHUD") : nullptr;
    return hud && hud->is_a(lk_.find_class("TdGame.TdHUD")) ? hud : nullptr;
}

// 0x01213e00 and 0x01213e50: from the start of the action to its end the look of the player finds nothing.
void Matinee::animate_focus(TrackInst* ti, bool on) {
    ti->saved = on;
    if (auto* hud = player_display()) world_.set_bool(hud, "bAnimatedFocusDistance", on);
}

// Also where a scene goes away without its end, so that no picture stays black.
void Matinee::end_fades(Play& play) {
    for (auto& group : play.groups)
        for (auto& track : group.tracks) {
            if (track.kind != TrackFade || !track.saved) continue;
            track.saved = false;
            if (auto* player = world_.local_player())
                me_end_camera_fade(world_, player->controller(), get_bool(track.track, "bPersistFade"));
        }
}

// The rotation that a move track gives at a time (0x00e41080).
Rot3 Matinee::track_rotation(Object* track, const TrackMeta& m, float time) const {
    if (!bool_at(track, m.by_quat)) return euler_rotation(eval_curve_vec(m.euler, time, float_at(track, m.ang_tension)));
    if (!m.euler.valid()) return {};
    const auto* keys = reinterpret_cast<const ScriptArray*>(m.euler.base + m.euler.points->offset);
    const int32_t count = keys->data ? keys->num : 0;
    const auto key_at = [&](int32_t i) {
        const uint8_t* key = static_cast<const uint8_t*>(keys->data) + i * m.euler.stride;
        MatineeTurnKey out;
        std::memcpy(&out.time, key + m.euler.in->offset, 4);
        std::memcpy(&out.euler, key + m.euler.out->offset, sizeof out.euler);
        return out;
    };
    if (matinee_keys_slow || count <= 0) return matinee_rotation_by_quat(count, time, key_at);
    const auto time_at = [&](int32_t i) {
        float at;
        std::memcpy(&at, static_cast<const uint8_t*>(keys->data) + i * m.euler.stride + m.euler.in->offset, 4);
        return at;
    };
    const int32_t before = m.euler.place.find(keys->data, count, time, false, time_at);
    check_key_place(before, count, time, false, time_at);
    const MatineeTurnKey a = key_at(std::max(before, 0));
    if (before < 0 || before + 1 >= count) return euler_rotation(a.euler);
    const MatineeTurnKey b = key_at(before + 1);
    const float alpha = std::min(std::max((time - a.time) / (b.time - a.time), 0.f), 1.f);
    const Rot3 from = euler_rotation(a.euler), to = euler_rotation(b.euler), out = matinee_turn_between(m.turn, from, to, alpha);
#if ME_HOST_CHECKS
    if (key_audit.on) {
        const Rot3 again = matinee_turn_between(from, to, alpha);
        ++key_audit.turns;
        key_audit.other += again.pitch != out.pitch || again.yaw != out.yaw || again.roll != out.roll;
    }
#endif
    return out;
}

void Matinee::save_move_reference(TrackInst* ti, float time) const {
    const TrackMeta& m = ti->meta;
    if (ti->kind != TrackMove || byte_at(ti->track, m.move_frame) != 1) return;
    // UE3's relative movement reference is inverse(KeyAtPosition) * ActorTM.
    // The raw actor-frame flag opts out of the key offset when present.
    const bool raw = bool_at(ti->track, m.raw_actor_frame);
    ti->move_reference_pos = raw ? Vec3{} :
        eval_curve_vec(m.pos, time, float_at(ti->track, m.lin_tension));
    ti->move_reference_rot = raw ? Rot3{} :
        track_rotation(ti->track, m, time);
}

// Binds the immutable metadata a track evaluation resolves by name. Values
// (flags, tensions, the curve and key array contents) are still read live in
// update_track and fire_events, so anything script can change is observed.
void Matinee::bind_track_meta(TrackInst* ti) const {
    if (!ti || !ti->track || !ti->track->cls || !ti->track->props) return;
    Object* t = ti->track;
    TrackMeta& m = ti->meta;
    auto prop = [&](const char* name) { return t->cls->find_prop(names().make(name)); };
    m.disable = prop("bDisableTrack");
    if (ti->actor && ti->actor->cls) {
        m.actor_hidden = ti->actor->cls->find_prop(names().make("bHidden"));
        m.actor_physics = ti->actor->cls->find_prop(names().make("Physics"));
    }
    switch (ti->kind) {
    case TrackMove: {
        m.pos = curve(t, "PosTrack");
        m.euler = curve(t, "EulerTrack");
        m.move_frame = prop("MoveFrame");
        const uint32_t raw_frame = names().find("bUseRawActorTMforRelativeToInitial");
        if (raw_frame) m.raw_actor_frame = t->cls->find_prop(Name{raw_frame});
        m.rot_mode = prop("RotMode");
        m.lin_tension = prop("LinCurveTension");
        m.ang_tension = prop("AngCurveTension");
        m.look_at_group = prop("LookAtGroupName");
        m.by_quat = prop("bUseQuatInterpolation");
        m.no_move = prop("bDisableMovement");
        m.lookup = prop("LookupTrack");
        if (m.lookup && m.lookup->pk == PropKind::Struct) {
            Struct* ls = struct_of(m.lookup);
            m.lookup_points = prop_of(ls, "Points");
            if (m.lookup_points && m.lookup_points->pk == PropKind::Array) {
                Property* in = prop_inner(m.lookup_points);
                m.lookup_stride = in ? prop_element_stride(in) : 0;
                Struct* ps = struct_of(in);
                m.lookup_time = ps ? prop_of(ps, "Time") : nullptr;
                m.lookup_group = ps ? prop_of(ps, "GroupName") : nullptr;
            }
        }
        break;
    }
    case TrackFocus:
    case TrackFade:
    case TrackFloatMaterial:
    case TrackFloatParticle:
    case TrackFloatProp:
        m.pos = curve(t, "FloatTrack");
        m.curve_tension = prop("CurveTension");
        break;
    case TrackVectorProp:
    case TrackColorProp:
    case TrackVectorMaterial:
    case TrackLinearColorProp: {
        m.pos = curve(t, ti->kind == TrackLinearColorProp ? "LinearColorTrack" : "VectorTrack");
        m.curve_tension = prop("CurveTension");
        if (ti->prop && ti->prop->pk == PropKind::Struct) {
            Struct* ds = struct_of(ti->prop);
            if (ti->kind == TrackColorProp || ti->kind == TrackLinearColorProp) {
                m.dest_x = prop_of(ds, "R");
                m.dest_y = prop_of(ds, "G");
                m.dest_z = prop_of(ds, "B");
            } else {
                m.dest_x = prop_of(ds, "X");
                m.dest_y = prop_of(ds, "Y");
                m.dest_z = prop_of(ds, "Z");
            }
        }
        break;
    }
    case TrackEvent: {
        m.keys = prop("EventTrack");
        if (m.keys && m.keys->pk == PropKind::Array) {
            Property* in = prop_inner(m.keys);
            m.key_stride = in ? prop_element_stride(in) : 0;
            Struct* ks = struct_of(in);
            m.key_time = ks ? prop_of(ks, "Time") : nullptr;
            m.key_name = ks ? prop_of(ks, "EventName") : nullptr;
        }
        m.fire_fwd = prop("bFireEventsWhenForwards");
        m.fire_back = prop("bFireEventsWhenBackwards");
        m.fire_jump_fwd = prop("bFireEventsWhenJumpingForwards");
        break;
    }
    case TrackToggle:
    case TrackVisibility: {
        m.keys = prop(ti->kind == TrackToggle ? "ToggleTrack" : "VisibilityTrack");
        if (m.keys && m.keys->pk == PropKind::Array) {
            Property* in = prop_inner(m.keys);
            m.key_stride = in ? prop_element_stride(in) : 0;
            Struct* ks = struct_of(in);
            m.key_time = ks ? prop_of(ks, "Time") : nullptr;
            m.key_action = ks ? prop_of(ks, ti->kind == TrackToggle ? "ToggleAction" : "Action") : nullptr;
        }
        break;
    }
    default:
        break;
    }
}

// 0x00e112f0: "Component.Property" names a component by its own name or by
// the one it has in the class of the actor. A struct of the actor can stand
// there too; no scene of the game has one.
void Matinee::bind_track_property(TrackInst* ti) {
    Object* actor = ti->actor;
    if (!actor || !actor->cls || !actor->props || ti->prop_name.empty()) return;
    const size_t dot = ti->prop_name.find('.');
    ti->holder = actor;
    if (dot != std::string::npos) {
        const Name want = names().make(ti->prop_name.substr(0, dot));
        const auto in_class = [&](Object* o) { return o->archetype ? o->archetype->name : o->name; };
        const auto components = object_array(actor, "Components");
        const auto pick = [&](const std::vector<Object*>& list, const auto& name) -> Object* {
            for (Object* o : list) if (o->outer == actor && name(o) == want) return o;  // not the one of the class
            return nullptr;
        };
        ti->holder = pick(components, [](Object* o) { return o->name; });
        if (!ti->holder) ti->holder = pick(components, in_class);
        for (Property* p : actor->cls->all_props) {
            if (ti->holder) break;
            if ((p->pk != PropKind::Object && p->pk != PropKind::Component) || p->array_dim > 1) continue;
            Object* o = nullptr;
            std::memcpy(&o, actor->props + p->offset, sizeof o);
            if (o && o->outer == actor && in_class(o) == want) ti->holder = o;
        }
    }
    if (ti->holder && ti->holder->cls && ti->holder->props)
        ti->prop = ti->holder->cls->find_prop(names().make(dot == std::string::npos ? ti->prop_name : ti->prop_name.substr(dot + 1)));
}

void Matinee::save_track_property(TrackInst* ti) {
    if (!ti || !ti->prop || !ti->actor || !ti->holder->props) return;
    uint8_t* a = ti->holder->props + ti->prop->offset;
    ti->prop_saved = true;
    switch (ti->prop->pk) {
    case PropKind::Float: std::memcpy(&ti->saved_float, a, 4); break;
    case PropKind::Struct: {
        Struct* s = struct_of(ti->prop);
        if (!s) break;
        Property* x = prop_of(s, "X");
        if (!x) x = prop_of(s, "R");
        Property* y = prop_of(s, "Y");
        if (!y) y = prop_of(s, "G");
        Property* z = prop_of(s, "Z");
        if (!z) z = prop_of(s, "B");
        if (x) std::memcpy(&ti->saved_vec.x, a + x->offset, 4);
        if (y) std::memcpy(&ti->saved_vec.y, a + y->offset, 4);
        if (z) std::memcpy(&ti->saved_vec.z, a + z->offset, 4);
        break;
    }
    default: break;
    }
}

// ---------------------------------------------------------------------------
// Playback
// ---------------------------------------------------------------------------
void Matinee::activate(Object* op, int input) {
    if (!op) return;
    Play& play = plays_[op];
    if (!play.initialized) init_play(op, &play);
    const int in = input < 0 ? 0 : input;
    if (lk_.profile() == GameProfile::MirrorsEdge) return give_input(op, play, 1u << std::min(in, 31));
    const char* what = "play";
    play.ended = false;
    // A replay after completion re-saves the pose the tracks start from. The
    // actor stands where the action left it, so the key at that position is
    // the reference of a relative movement, whichever way it now plays.
    const auto save_start = [&] {
        for (GroupInst& gi : play.groups)
            for (TrackInst& ti : gi.tracks) {
                if (!ti.saved) {
                    save_actor(nullptr, &ti);
                    save_move_reference(&ti, get_float(op, "Position"));
                }
                if (!ti.prop_saved) save_track_property(&ti);
            }
    };
    switch (in) {
    case 0: {  // Play
        const bool active = play.playing;
        const bool rewind = get_bool(op, "bRewindOnPlay") || get_bool(op, "bRewindIfAlreadyPlaying");
        if (active && !rewind) {
            if (play.paused) {
                // Play resumes a paused action from its current position.
                play.paused = false;
                set_bool(op, "bPaused", false);
                trace("matinee resume " + label(op) + " at " + std::to_string(play.position));
                return;
            }
            trace("matinee play " + label(op) + " (already playing, no rewind flag)");
            return;
        }
        const bool keep = active && get_bool(op, "bNoResetOnRewind") &&
                          !get_bool(op, "bRewindIfAlreadyPlaying");
        if (!keep) {
            float start = get_bool(op, "bForceStartPos") ? get_float(op, "ForceStartPosition") : 0.f;
            if (start < 0.f || start > play.length) start = 0.f;
            play.position = start;
            play.include_initial_position = true;
        }
        save_start();
        play.playing = true;
        play.paused = false;
        play.reverse = false;
        play.finished = false;
        ++starts_;
        break;
    }
    case 1:  // Reverse
        save_start();
        play.position = play.length;
        play.include_initial_position = true;
        play.reverse = true;
        play.playing = true;
        play.paused = false;
        play.finished = false;
        ++starts_;
        what = "reverse";
        break;
    case 2:  // Stop
        stop_play(&play, true);
        return;
    case 3:  // Pause
        if (!play.playing) {
            trace("matinee pause " + label(op) + " (not playing)");
            return;
        }
        play.paused = true;
        set_bool(op, "bPaused", true);
        trace("matinee pause " + label(op) + " at " + std::to_string(play.position));
        return;
    case 4:  // Change Dir
        play.reverse = !play.reverse;
        trace(std::string("matinee change dir ") + (play.reverse ? "backward " : "forward ") + label(op));
        return;
    case 5:  // BlendOut
        note("matinee-blendout",
             "Matinee: the BlendOut input changes the action's blend weight; there is no weighted "
             "blend, so playback continues");
        divergences_["blend weight"]++;
        return;
    case 6:  // BlendIn
        note("matinee-blendin",
             "Matinee: the BlendIn input changes the action's blend weight; there is no weighted "
             "blend, so playback continues");
        divergences_["blend weight"]++;
        return;
    default:
        trace("matinee unknown input " + std::to_string(in) + " " + label(op));
        return;
    }
    bind_cast(op, play);
    start_director(play);
    mset_float(op, MoPosition, play.position);
    mset_bool(op, MoBIsPlaying, play.playing);
    mset_bool(op, MoBPaused, play.paused);
    mset_bool(op, MoBReversePlayback, play.reverse);
    trace(std::string("matinee ") + what + " " + label(op) + " length " +
          std::to_string(play.length) + " groups " + std::to_string(play.groups.size()) +
          (play.looping ? " looping" : ""));
}

void Matinee::bind_cast(Object* op, Play& play) {
    for (const auto& group : play.groups) {
        if (!group.anim_control || !group.actor) continue;
        auto bound = anim_channels_.find(group.actor);
        if (bound == anim_channels_.end()) continue;
        auto& channel = bound->second;
        const auto previous = plays_.find(channel.op);
        // A looping idle and its successor share a single skeletal channel.
        // A checkpoint can also replace a demonstration before it finishes.
        if (previous != plays_.end() && previous->first != op && previous->second.playing)
            stop_play(&previous->second, false);
        channel = {op, group.anim_control};
        // The player can be a second participant on the rig's connector.
        // Resolve it at activation, after Kismet has filled the variable.
        // A simulation without a HUD keeps driving the pawn.
        // USeqAct_Interp creates an instance for each linked actor (0x00e4f688..0x00e4f793).
        // A pawn on this connector takes animation control even on a full skeletal rig.
        if (!vm_.me_state || !vm_.me_state->hud || !vm_.me_state->matinee_cast || !world_.local_player()) continue;
        auto* pawn = world_.get_object(world_.local_player()->controller(), "Pawn");
        if (!world_.is_live(pawn)) continue;
        // Kismet resolves a literal link description, while group names are FNames.
        const auto links = apt::property(op, "VariableLinks");
        const auto group_name = lower(group.name);
        bool has_pawn = false;
        for (int i = 0; i < links.array().num && !has_pawn; ++i) {
            const auto desc = str_get(links.element(i).field("LinkDesc").as<ScriptArray>(PropKind::Str));
            if (lower(desc) != group_name) continue;
            const auto actors = kismet_.linked_object_values(op, desc);
            has_pawn = std::find(actors.begin(), actors.end(), pawn) != actors.end();
        }
        if (!has_pawn) continue;
        vm_.me_state->matinee_cast->begin_player(group.actor, pawn);
        const auto sets = object_array(group.group, "GroupAnimSets");
        world_.event_parms(pawn, "BeginAnimControl", [&](Function* fn, uint8_t* args) {
            auto* p = fn->find_prop(names().make("InAnimSets"));
            if (!p || p->pk != PropKind::Array || sets.empty()) return;
            auto& out = *reinterpret_cast<ScriptArray*>(args + p->offset);
            array_resize(out, int32_t(sets.size()), sizeof(Object*));
            std::memcpy(out.data, sets.data(), sets.size() * sizeof(Object*));
        });
    }
}

MatineeClock::Rules Matinee::rules(const Play& play) const {
    MatineeClock::Rules r;
    const MOpFields* fields = one_class(play.op);
    r.looping = mget_bool(play.op, MoBLooping, fields);
    r.rewind = mget_bool(play.op, MoBRewindOnPlay, fields);
    r.rebase = mget_bool(play.op, MoBNoResetOnRewind, fields);
    r.rewind_if_playing = mget_bool(play.op, MoBRewindIfAlreadyPlaying, fields);
    r.force_start = mget_bool(play.op, MoBForceStartPos, fields);
    r.start = mget_float(play.op, MoForceStartPosition, fields);
    r.length = play.length;
    r.rate = mget_float(play.op, MoPlayRate, fields);
    return r;
}

void Matinee::act(Play& play, MatineeClock::Act how, float to, float dt) {
    if (how != MatineeClock::Act::Rebase) {
        update_tracks(&play, to, play.position, how == MatineeClock::Act::Jump, false, dt);
        play.prev_position = play.position;
        return;
    }
    // 0x00e51ca0: the relative moves start again from where their actors stand, with the key at 0.
    for (GroupInst& gi : play.groups)
        for (TrackInst& ti : gi.tracks) {
            if (ti.kind != TrackMove || !ti.actor) continue;
            const auto physics = ti.saved_physics;
            const bool hidden = ti.saved_hidden, kept = ti.saved;
            ti.saved = false;
            save_actor(nullptr, &ti);
            if (kept) ti.saved_physics = physics, ti.saved_hidden = hidden;
            save_move_reference(&ti, to);
        }
}

void Matinee::store(const Play& play) {
    const MOpFields* fields = one_class(play.op);
    mset_float(play.op, MoPosition, play.position, fields);
    mset_bool(play.op, MoBIsPlaying, play.playing, fields);
    mset_bool(play.op, MoBPaused, play.paused, fields);
    mset_bool(play.op, MoBReversePlayback, play.reverse, fields);
}

// The first update of an action reads the inputs that activated it once more: a Change Dir
// that starts an action turns it twice (0x00e52070, then 0x00e522e0).
void Matinee::activate_all(Object* op, unsigned pulses) {
    Play& play = plays_[op];
    if (!play.initialized) init_play(op, &play);
    give_input(op, play, pulses);
}

void Matinee::give_input(Object* op, Play& play, unsigned pulse) {
    static const char* const said[] = {"play", "reverse", "stop", "pause", "change dir"};
    int input = 0;
    while (input < 5 && !(pulse >> input & 1)) ++input;
    if (input > 4) {
        note("matinee-blend", "Matinee: the PC reads no input after Change Dir (0x00e522e0)");
        return;
    }
    const bool was_playing = play.playing, first = !play.active;
    const auto move = [&](MatineeClock::Act how, float to) { act(play, how, to, 0.f); };
    play.position = mget_float(op, MoPosition);
    play.active = play.given = true;
    const auto r = rules(play);
    if (first) {
        play.no_scene = play.playing || !(pulse & (MatineeClock::Play | MatineeClock::Reverse | MatineeClock::ChangeDir));
        // 0x00e4f380. The actor stands where the action left it, so the key at that
        // position is the reference of a relative move, whichever way it now plays.
        if (!play.no_scene) {
            for (GroupInst& gi : play.groups)
                for (TrackInst& ti : gi.tracks) {
                    if (ti.kind == TrackFocus) {
                        animate_focus(&ti, true);
                        continue;
                    }
                    if (ti.kind == TrackFace) {  // the PC makes its tracks anew
                        ti.face_first = true;
                        ti.face_last = play.position;
                        continue;
                    }
                    if (!ti.saved) {
                        save_actor(nullptr, &ti);
                        save_move_reference(&ti, play.position);
                    }
                    if (!ti.prop_saved) save_track_property(&ti);
                }
            // The groups are ready (0x00e520e8) before Play may rewind (0x00e520fb).
            bind_cast(op, play);
        }
        play.activated(pulse, r, move);
    }
    if (play.no_scene) {  // 0x00e3c340 sets no position without a scene
        const float stays = play.position;
        play.input(pulse, r, [](MatineeClock::Act, float) {});
        play.position = stays;
    } else {
        play.input(pulse, r, move);
    }
    if (play.playing && !was_playing) {
        ++starts_;
        play.finished = false;
        start_director(play);
    }
    if (!play.playing) play.director_finished = -1;
    store(play);
    if (kismet_.trace_enabled())
        trace(std::string("matinee ") + said[input] + " " + label(op) + " at " + std::to_string(play.position) + " length " +
              std::to_string(play.length) + (play.playing ? play.reverse ? " backward" : " forward" : " still") +
              (play.paused ? " paused" : "") + (r.looping ? " looping" : ""));
}

// One update without a new input. True when it is the last one.
bool Matinee::step(Object* op, Play& play, float dt) {
    if (!play.playing) {
        // An input keeps the action for one more update; the one that finds nothing
        // that plays sends the output and gives the actors back (0x00e44f80).
        if (std::exchange(play.given, false)) return false;
        if (!std::exchange(play.active, false)) return true;
        play.finished = true;
        if (const int output = play.no_scene ? -1 : play.output(play.length); output >= 0) {
            ++(output ? reversals_ : completions_);
            if (kismet_.trace_enabled()) trace(std::string("matinee ") + (output ? "reversed " : "complete ") + label(op));
            fire_output(&play, output);
        }
        terminate(&play, false);
        return true;
    }
    play.given = false;
    if (play.paused || play.no_scene) return false;
    const bool round = play.step(dt, rules(play), [&](MatineeClock::Act how, float to) { act(play, how, to, dt); });
    if (round) ++loops_;
    if (!play.playing) {
        if (play.director) play.director_finished = kismet_.frame();
        if (!play.reverse && engine_events && get_bool(op, "bIsSkippable")) engine_event("matinee_completed", op);
    }
    store(play);
    return false;
}

bool Matinee::wants_update(Object* op) const {
    auto it = plays_.find(op);
    if (it == plays_.end()) return false;
    const Play& p = it->second;
    if (!p.data) return false;
    return p.active || p.playing || p.paused;
}

bool Matinee::has_data(Object* op) const {
    auto it = plays_.find(op);
    if (it != plays_.end()) return it->second.data != nullptr;
    return resolve_data(op) != nullptr;
}

void Matinee::start_director(Play& play) {
    if (!play.director) return;
    play.director_finished = -1;
    directors_.erase(std::remove(directors_.begin(), directors_.end(), &play), directors_.end());
    directors_.push_back(&play);
}

// The two calls that both functions below make: PlayerController.SetViewTarget and the event NotifyDirectorControl.
void Matinee::look_at(Object* target, float blend, bool directed, bool turn) {
    auto* pc = directed_player;
    const auto notify = [&] {
        world_.event_parms(pc, "NotifyDirectorControl", [&](Function* fn, uint8_t* args) {
            if (auto* now = fn->find_prop(names().make("bNowControlling"))) bool_set(now, args + now->offset, directed);
        });
    };
    if (directed && turn) notify();
    if (target)
        world_.event_parms(pc, "SetViewTarget", [&](Function* fn, uint8_t* args) {
            if (auto* to = fn->find_prop(names().make("NewViewTarget"))) std::memcpy(args + to->offset, &target, sizeof target);
            auto* params = fn->find_prop(names().make("TransitionParams"));
            auto* type = params ? prop_struct_type(params) : nullptr;
            if (!type) return;
            const float exponent = 2.f;
            if (auto* time = type->find_prop(names().make("BlendTime"))) std::memcpy(args + params->offset + time->offset, &blend, sizeof blend);
            if (auto* how = type->find_prop(names().make("BlendFunction"))) args[params->offset + how->offset] = 1;
            if (auto* exp = type->find_prop(names().make("BlendExp"))) std::memcpy(args + params->offset + exp->offset, &exponent, sizeof exponent);
        });
    if (!directed && turn) notify();
}

static Object* view_target_of(Object* pc) {
    auto* camera = get_object(pc, "PlayerCamera");
    return camera ? apt::property(camera, "ViewTarget").field("Target").object() : get_object(pc, "ViewTarget");
}

// UInterpTrackDirector::UpdateTrack (0x00e42290), with the group of a cut from 0x00e3ce70: the last one that has begun. At
// the very time of the first cut nothing has begun yet, but a later cut begins at its own time.
void Matinee::direct_view(Play& play, float time) {
    if (!directed_player || !play.director || apt::property(play.director, "bDisableTrack").flag()) return;
    Object* actor = nullptr;
    float blend = 0.f;
    const auto cuts = apt::property(play.director, "CutTrack");
    for (int i = 0; i < cuts.array().num; ++i) {
        const auto cut = cuts.element(i);
        const float at = cut.field("Time").as<float>(PropKind::Float, INFINITY);
        if (i ? at > time : at >= time) break;
        const auto group = play.group_by_name.find(name_key(cut.field("TargetCamGroup").as<Name>(PropKind::Name)));
        actor = group == play.group_by_name.end() ? nullptr : play.groups[group->second].actor;
        blend = cut.field("TransitionTime").as<float>(PropKind::Float);
    }
    auto* now = view_target_of(directed_player);
    if (actor && actor != directed_player && !apt::property(actor, "bDeleteMe").flag()) {
        if (now == actor) return;
        const bool first = !play.view_before;
        if (first) play.view_before = now;
        look_at(actor, blend, true, first);
    } else if (play.view_before) {
        look_at(apt::property(play.view_before, "bDeleteMe").flag() ? nullptr : play.view_before, blend, false, true);
        play.view_before = nullptr;
    }
}

// UInterpTrackInstDirector::TermTrackInst (0x00e424a0): the player looks where he looked before.
void Matinee::end_direct_view(Play& play) {
    if (!directed_player || !play.director) return;
    auto* before = play.view_before;
    if (before && (apt::property(before, "bDeleteMe").flag() || view_target_of(directed_player) == before)) before = nullptr;
    look_at(before, 0.f, false, true);
    play.view_before = nullptr;
}

Matinee::DirectorView Matinee::director_view(Vec3& location, Object** target,
                                             DirectorSample* sample) const {
    if (sample) *sample = {};
    if (target) *target = nullptr;
    DirectorView result = DirectorView::None;
    for (auto it = directors_.rbegin(); it != directors_.rend(); ++it) {
        const Play& p = **it;
        if (!p.playing) {
            // Streaming precedes Kismet. On the first pass after completion
            // the output is still queued. Its remote actions can run on the
            // following pass. Count Kismet updates so a pause consumes neither.
            if (result != DirectorView::None || p.director_finished < 0 ||
                kismet_.frame() - p.director_finished > 1) continue;
        }
        if (apt::property(p.director, "bDisableTrack").flag()) continue;
        const auto cuts = apt::property(p.director, "CutTrack");
        for (int i = cuts.array().num; i > 0; --i) {
            const auto cut = cuts.element(i - 1);
            if (cut.field("Time").as<float>(PropKind::Float, INFINITY) > p.position) continue;
            const Name group = cut.field("TargetCamGroup").as<Name>(PropKind::Name);
            const auto found = p.group_by_name.find(name_key(group));
            if (found == p.group_by_name.end()) break;
            Object* camera = p.groups[found->second].actor;
            if (!apt::is_a(camera, "CameraActor") || apt::property(camera, "bDeleteMe").flag()) break;
            const auto pos = apt::property(camera, "Location");
            if (!pos.data || pos.property->pk != PropKind::Struct ||
                pos.property->elem_size < int(sizeof(Vec3))) break;
            const Vec3 v = pos.as<Vec3>(PropKind::Struct);
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) break;
            location = v;
            if (target) *target = camera;
            if (sample) *sample = {p.data, p.position};
            if (p.playing) return DirectorView::Active;
            result = DirectorView::Handoff;
            break;
        }
    }
    return result;
}

bool Matinee::update(Object* op, float dt) {
    const CountScope scope;
    auto it = plays_.find(op);
    if (it == plays_.end()) {
        Play& p = plays_[op];
        init_play(op, &p);
        it = plays_.find(op);
    }
    Play& p = it->second;
    if (!p.data) return true;
    if (lk_.profile() == GameProfile::MirrorsEdge) return step(op, p, dt);
    if (!p.playing) {
        if (p.ended) {
            p.ended = false;
            fire_output(&p, p.reverse ? 1 : 0);
            terminate(&p, false);
        }
        return true;
    }
    if (p.paused) return false;
    if (p.length <= 0.f) {
        if (p.looping) {
            // An empty looping Matinee stays at 0 and keeps the action latent.
            mset_float(op, MoPosition, 0.f);
            return false;
        }
        p.position = 0.f;
        p.finished = true;
        p.playing = false;
        if (kismet_.chained()) return !(p.ended = true);
        fire_output(&p, p.reverse ? 1 : 0);
        terminate(&p, false);
        return true;
    }
    float rate = mget_float(op, MoPlayRate);
    if (rate == 0.f) rate = 1.f;
    const float old = p.position;
    float next = old + dt * rate * (p.reverse ? -1.f : 1.f);
    bool complete = false;
    bool wrapped = false;
    if (next > p.length) {
        if (p.looping) {
            next = detmath::fmod(next, p.length);
            if (next < 0.f) next += p.length;
            wrapped = true;
            ++loops_;
        } else {
            next = p.length;
            complete = true;
        }
    } else if (next < 0.f) {
        if (p.looping) {
            next = detmath::fmod(next, p.length);
            if (next < 0.f) next += p.length;
            wrapped = true;
            ++loops_;
        } else {
            next = 0.f;
            complete = true;
        }
    }
    if (wrapped) {
        // The wrap is two monotonic ranges for the event/visibility cursors.
        if (p.reverse) {
            update_tracks(&p, 0.f, old, false, p.include_initial_position);
            update_tracks(&p, next, p.length, false, true, dt);
        } else {
            update_tracks(&p, p.length, old, false, p.include_initial_position);
            update_tracks(&p, next, 0.f, false, true, dt);
        }
    } else {
        update_tracks(&p, next, old, false, p.include_initial_position && next != old, dt);
    }
    if (wrapped || next != old) p.include_initial_position = false;
    p.prev_position = old;
    p.position = next;
    mset_float(op, MoPosition, p.position);
    if (complete) {
        p.finished = true;
        p.playing = false;
        if (p.director) p.director_finished = kismet_.frame();
        p.paused = false;
        mset_bool(op, MoBIsPlaying, false);
        if (p.reverse) {
            ++reversals_;
            trace("matinee reversed " + label(op));
        } else {
            ++completions_;
            trace("matinee complete " + label(op));
            if (engine_events && get_bool(op, "bIsSkippable")) engine_event("matinee_completed", op);
        }
        // 0x00e522e0: the update that reaches the end goes on. The next one
        // finds nothing that plays and ends the action.
        if (kismet_.chained()) return !(p.ended = true);
        fire_output(&p, p.reverse ? 1 : 0);
        terminate(&p, false);
        return true;
    }
    return false;
}

void Matinee::stop_input(Object* op) {
    auto it = plays_.find(op);
    if (it == plays_.end()) return;
    if (lk_.profile() == GameProfile::MirrorsEdge) {  // 0x00e39c60
        it->second.playing = it->second.paused = false;
        store(it->second);
        return;
    }
    stop_play(&it->second, true);
}

// The Stop that a script sets on the input link (0x00e5232a). The action ends
// with its next update, and its actors stay where the rewind put them.
void Matinee::halt(Object* op) {
    auto it = plays_.find(op);
    if (it == plays_.end() || !it->second.active) return;
    give_input(op, it->second, MatineeClock::Stop);
    it->second.given = false;  // the caller spends the whole update on it
}

void Matinee::stop_play(Play* play, bool restore) {
    if (!play) return;
    play->director_finished = -1;
    play->active = false;
    play->playing = false;
    play->paused = false;
    play->finished = true;
    play->include_initial_position = false;
    if (play->op) {
        mset_bool(play->op, MoBIsPlaying, false);
        mset_bool(play->op, MoBPaused, false);
        mset_float(play->op, MoPosition, play->position);
        trace("matinee stop " + label(play->op));
    }
    terminate(play, restore);
}

void Matinee::terminate(Play* play, bool restore) {
    if (!play) return;
    stop_sounds(play, true);
    end_fades(*play);
    end_direct_view(*play);
    std::set<Object*> finished;
    for (GroupInst& gi : play->groups) {
        for (TrackInst& ti : gi.tracks) {
            if (ti.kind == TrackFocus && ti.saved) animate_focus(&ti, false);
            if (!ti.actor || ti.kind == TrackFocus || ti.kind == TrackFade) continue;
            if (ti.kind == TrackFace) {
                stop_face(ti);
                continue;
            }
            if (restore && ti.saved) {
                if (ti.kind == TrackMove) {
                    set_move_pose(ti.actor, &ti.saved_loc, &ti.saved_rot, false, 0.f);
                } else {
                    world_.set_vec(ti.actor, "Location", ti.saved_loc);
                    world_.set_rot(ti.actor, "Rotation", ti.saved_rot);
                }
                if (ti.prop_saved && ti.prop) {
                    uint8_t* a = ti.holder->props + ti.prop->offset;
                    if (ti.prop->pk == PropKind::Float)
                        std::memcpy(a, &ti.saved_float, 4);
                    else if (ti.prop->pk == PropKind::Struct) {
                        Struct* s = struct_of(ti.prop);
                        Property* x = s ? prop_of(s, "X") : nullptr;
                        if (!x) x = s ? prop_of(s, "R") : nullptr;
                        Property* y = s ? prop_of(s, "Y") : nullptr;
                        if (!y) y = s ? prop_of(s, "G") : nullptr;
                        Property* z = s ? prop_of(s, "Z") : nullptr;
                        if (!z) z = s ? prop_of(s, "B") : nullptr;
                        if (x) std::memcpy(a + x->offset, &ti.saved_vec.x, 4);
                        if (y) std::memcpy(a + y->offset, &ti.saved_vec.y, 4);
                        if (z) std::memcpy(a + z->offset, &ti.saved_vec.z, 4);
                    }
                    world_.stored(ti.holder, ti.prop);
                }
                set_bool(ti.actor, "bHidden", ti.saved_hidden);
            }
            if (ti.saved) {
                set_byte(ti.actor, "Physics", ti.saved_physics);
                ti.saved = false;
            }
            if (finished.insert(ti.actor).second) call_actor_event(ti.actor, "InterpolationFinished");
        }
        give_body_back(gi);
    }
}

// 0x00e3fe00: a group with a track of animation gives the body back with the scene. The delay on the action that gives the
// input back (one second after the bag handoff) holds the input only.
void Matinee::give_body_back(const GroupInst& gi) {
    if (!gi.anim_control || !gi.actor || !vm_.me_state || !vm_.me_state->matinee_cast) return;
    if (auto* pawn = vm_.me_state->matinee_cast->player_of(gi.actor); pawn && world_.is_live(pawn))
        world_.event(pawn, "FinishAnimControl");
}

// 0x00e3d650, with every end of a scene.
void Matinee::stop_face(const TrackInst& ti) {
    if (world_.is_live(ti.actor)) animtree_faces(lk_).stop(world_.get_object(ti.actor, "SkeletalMeshComponent"));
}

// USeqAct_Interp::CleanUp (0x00e44e90): each track and group ends (0x00e3fb20), nothing goes back to where it was, no output
// fires and no actor hears InterpolationFinished. The sequence of the level does not tick again.
void Matinee::clean_up(Object* op) {
    auto it = plays_.find(op);
    if (it == plays_.end()) return;
    Play& play = it->second;
    if (!(play.active || play.playing || play.paused) || play.no_scene) {
        directors_.erase(std::remove(directors_.begin(), directors_.end(), &play), directors_.end());
        plays_.erase(it);
        return;
    }
    stop_sounds(&play, true);
    end_fades(play);
    end_direct_view(play);
    for (GroupInst& gi : play.groups) {
        for (TrackInst& ti : gi.tracks) {
            if (ti.kind == TrackFocus && ti.saved) animate_focus(&ti, false);
            if (ti.kind == TrackFace) stop_face(ti);
        }
        give_body_back(gi);
    }
    // Those scripts may start another scene: the list can have moved.
    it = plays_.find(op);
    if (it == plays_.end()) return;
    directors_.erase(std::remove(directors_.begin(), directors_.end(), &it->second), directors_.end());
    plays_.erase(it);
}

void Matinee::detach(Object* op) {
    auto it = plays_.find(op);
    if (it == plays_.end()) return;
    it->second.playing = false;
    it->second.paused = false;
    it->second.active = false;
}

std::vector<Object*> Matinee::ordered_plays() const {
    std::vector<Object*> ops;
    ops.reserve(plays_.size());
    for (const auto& pair : plays_) ops.push_back(pair.first);
    std::sort(ops.begin(), ops.end(), [&](Object* a, Object* b) {
        return vm_.object_order(a) < vm_.object_order(b);
    });
    return ops;
}

void Matinee::abort_for(Object* actor) {
    if (!actor) return;
    for (auto* op : ordered_plays()) {
        auto it = plays_.find(op);
        if (it == plays_.end()) continue;
        Play& p = it->second;
        bool drives = false;
        for (const GroupInst& gi : p.groups)
            if (gi.actor == actor) drives = true;
        if (drives && (p.playing || p.paused)) stop_play(&p, false);
    }
}

void Matinee::remove_actor(Object* actor) {
    movers_.erase(std::remove_if(movers_.begin(), movers_.end(), [&](const Mover& m) { return m.actor == actor; }), movers_.end());
    anim_channels_.erase(actor);
    bases_may_change();
    for (auto& kv : plays_) {
        for (GroupInst& gi : kv.second.groups)
            if (gi.actor == actor) gi.actor = nullptr;
        for (GroupInst& gi : kv.second.groups)
            for (TrackInst& ti : gi.tracks)
                if (ti.actor == actor) ti.actor = nullptr;
    }
}

void Matinee::fire_output(Play* play, int index) {
    if (!play || !play->op) return;
    bases_may_change();
    kismet_.activate_output_link(play->op, index);
}

// ---------------------------------------------------------------------------
// Track evaluation
// ---------------------------------------------------------------------------
void Matinee::stop_sounds(Play* play, bool finishing) {
    if (play->sounds.empty()) return;
    auto* audio = audio_instance(vm_);
    for (auto& lane : play->sounds) {
        if (!lane.instance) continue;
        if (audio && (!finishing || !apt::property(lane.track, "bContinueSoundOnMatineeEnd").flag()))
            audio->stop_director_cue(lane.instance);
        lane.instance = 0;
    }
}

void Matinee::play_sounds(Play* play, float time, float prev, bool include_prev) {
    auto* audio = audio_instance(vm_);
    if (!audio || time <= prev) return;
    for (auto& lane : play->sounds) {
        auto* track = lane.track;
        if (lane.dialogue && !play->director) continue;
        Object* source = nullptr;
        if (!lane.dialogue && lk_.profile() == GameProfile::MirrorsEdge) {
            const auto& group = play->groups[lane.group];
            if (!group.director && group.actor) {
                if (!world_.is_live(group.actor)) continue;
                source = group.actor;
            }
        }
        if (apt::property(track, "bDisableTrack").flag() ||
            apt::property(track, "bPlayOnReverse").flag()) continue;
        const auto keys = apt::property(track, lane.dialogue ? "FaceFXSeqs" : "Sounds");
        const auto cues = apt::property(track, "FaceFXSoundCueKeys");
        // FaceFX stores times and references as parallel arrays. Do not guess
        // a voice from a localized clip name, or pair a truncated table.
        if (lane.dialogue && keys.array().num != cues.array().num) continue;
        const bool pc = lk_.profile() == GameProfile::MirrorsEdge;
        for (int i = 0; i < keys.array().num; ++i) {
            const auto key = keys.element(i);
            const float at = key.field(lane.dialogue ? "StartTime" : "Time")
                                .as<float>(PropKind::Float, INFINITY);
            if (pc ? !matinee_sound_due(at, prev, time)
                   : !(at <= time && (at > prev || (include_prev && at == prev)))) continue;
            auto* cue = lane.dialogue ? cues.element(i).field("FaceFXSoundCue").object()
                                      : key.field("Sound").object();
            if (!apt::is_a(cue, "SoundCue")) continue;
            MatineeSoundLevel level{key.field("Volume").as<float>(PropKind::Float, 1.f), key.field("Pitch").as<float>(PropKind::Float, 1.f)};
            if (pc && !lane.dialogue) {
                const auto curve_of = curve(track, "VectorTrack");
                const bool keyed = curve_of.valid() && reinterpret_cast<const ScriptArray*>(curve_of.base + curve_of.points->offset)->num > 0;
                level = matinee_sound_level(level, keyed, keyed ? eval_curve_vec(curve_of, time, 0.f) : Vec3{});
            }
            if (!std::isfinite(level.volume) || !std::isfinite(level.pitch) || level.pitch <= 0.f) continue;
            audio->stop_director_cue(lane.instance);
            lane.instance = audio->play_director_cue(cue, level.volume, level.pitch, source, track);
        }
    }
}

void Matinee::update_tracks(Play* play, float time, float prev, bool jump, bool include_prev,
                            float simulation_dt) {
    if (!play) return;
    if (!play->sounds.empty()) {
        // PC 0x00e4ed20: a jump starts nothing and stops nothing. The voice ends with the
        // Matinee, unless bContinueSoundOnMatineeEnd lets it finish.
        if (jump || time < prev) {
            if (lk_.profile() != GameProfile::MirrorsEdge) stop_sounds(play, false);
        }
        else if (simulation_dt > 0.f) play_sounds(play, time, prev, include_prev);
    }
    for (GroupInst& gi : play->groups) {
        for (TrackInst& ti : gi.tracks)
            update_track(play, &gi, &ti, time, prev, jump, include_prev, simulation_dt);
        if (gi.anim_control && gi.actor && !jump && time > prev && vm_.me_state && vm_.me_state->matinee_cast)
            vm_.me_state->matinee_cast->play_events(world_, gi.actor, gi.anim_control, prev, time);
        if (gi.anim_control && gi.actor && vm_.me_state && vm_.me_state->matinee_cast)
            vm_.me_state->matinee_cast->pose_player(world_, gi.actor, gi.anim_control, time);
    }
    direct_view(*play, time);
}

Object* Matinee::lookup_actor(const Play& play, const TrackInst& ti, float time,
                              Object* fallback) const {
    const TrackMeta& m = ti.meta;
    Object* track = ti.track;
    if (!track || !track->props || !m.lookup || !m.lookup_points || !m.lookup_time ||
        !m.lookup_group || m.lookup_stride <= 0)
        return fallback;
    auto* arr = reinterpret_cast<ScriptArray*>(
        reinterpret_cast<uint8_t*>(track->props + m.lookup->offset) + m.lookup_points->offset);
    const uint8_t* pick = nullptr;
    for (int32_t i = 0; arr->data && i < arr->num; ++i) {
        const uint8_t* e =
            static_cast<const uint8_t*>(arr->data) + size_t(i) * size_t(m.lookup_stride);
        float t = 0;
        std::memcpy(&t, e + m.lookup_time->offset, 4);
        if (t <= time) pick = e;
    }
    if (!pick && arr->data && arr->num > 0) pick = static_cast<const uint8_t*>(arr->data);
    if (!pick) return fallback;
    Name n;
    std::memcpy(&n, pick + m.lookup_group->offset, sizeof n);
    if (n.none()) return fallback;
    auto it = play.group_by_name.find(name_key(n));
    if (it == play.group_by_name.end() || it->second < 0) return fallback;
    const GroupInst& target = play.groups[size_t(it->second)];
    return target.actor ? target.actor : fallback;
}

// 0x0045e400: a light of 0 to 1 to the byte the PC stores, for one part of a colour.
uint8_t me_colour_byte(float light) {
    const float byte = float(std::pow(double(light), 0.45454543828964233) * 255.);
    return byte > 0.f ? uint8_t(std::min(byte, 255.f)) : 0;
}

void Matinee::update_track(Play* play, GroupInst* gi, TrackInst* ti, float time, float prev,
                           bool jump, bool include_prev, float simulation_dt) {
    if (!ti || !ti->track || ti->track->props == nullptr) return;
    if (perf::on) perf::bump(perf::kMatineeTrack);
    const TrackMeta& m = ti->meta;
    Object* actor = ti->actor;
    if (!actor && ti->kind != TrackEvent && ti->kind != TrackFocus && ti->kind != TrackFade) return;
    if (bool_at(ti->track, m.disable)) return;
    switch (ti->kind) {
    case TrackMove: {
        Object* target = lookup_actor(*play, *ti, time, actor);
        if (!target) return;
        const uint8_t frame = byte_at(ti->track, m.move_frame);
        const uint8_t rot_mode = byte_at(ti->track, m.rot_mode);
        const float lin_t = float_at(ti->track, m.lin_tension);
        const CurveRef& pos_curve = m.pos;
        const CurveRef& rot_curve = m.euler;
        auto curve_keys = [](const CurveRef& c) {
            if (!c.valid()) return 0;
            auto* arr = reinterpret_cast<ScriptArray*>(c.base + c.points->offset);
            return arr->data ? arr->num : 0;
        };
        const bool has_pos = curve_keys(pos_curve) > 0;
        const bool has_rot = curve_keys(rot_curve) > 0;
        if (!has_pos && !has_rot) return;
        Vec3 loc = has_pos ? eval_curve_vec(pos_curve, time, lin_t) : Vec3{};
        Rot3 rot = has_rot ? track_rotation(ti->track, m, time) : Rot3{};
        if (frame == 1) {  // IMF_RelativeToInitial
            Vec3 base = ti->saved ? ti->saved_loc : world_.get_vec(target, "Location");
            Rot3 base_rot = ti->saved ? ti->saved_rot : world_.get_rot(target, "Rotation");
            if (ti->saved) follow_base(*ti, base, base_rot);
            const MatineePlace first{ti->move_reference_pos, ti->move_reference_rot};
            const auto place = matinee_place_from_start({loc, has_rot ? rot : first.rot}, {base, base_rot}, first);
            if (has_pos) loc = place.loc;
            if (has_rot) rot = place.rot;
        }
        if (rot_mode == 1 && has_pos) {  // IMR_LookAtGroup
            Name ln = name_at(ti->track, m.look_at_group);
            auto it = play->group_by_name.find(name_key(ln));
            if (it != play->group_by_name.end() && it->second >= 0) {
                Object* look = play->groups[size_t(it->second)].actor;
                if (look) {
                    // The PC reads the place that the actor has before this move (0x00e4163f).
                    rot = matinee_look_at(actor_loc(actor), actor_loc(look));
                }
            }
        }
        const bool drives_location = has_pos && !bool_at(ti->track, m.no_move);
        if (drives_location)
            loc = adjust_rail_move(target, loc, has_rot ? rot : actor_rot(target),
                                   simulation_dt);
        set_move_pose(target, drives_location ? &loc : nullptr,
                      has_rot || (rot_mode == 1 && has_pos) ? &rot : nullptr,
                      !jump && simulation_dt > 0.f, simulation_dt);  // the last step pushes too, it no longer plays then
        save_relative_pose(target);
        if ((has_pos || has_rot) && target == actor) {
            // An inactive relative seek (including SeqAct_Interp.Reset) is
            // not the start of playback. Another action may move this actor
            // before Play, so retain the key, not the pose at seek time.
            if (frame == 1 && !play->active && world_.linker().profile() == GameProfile::MirrorsEdge) {
                save_move_reference(ti, time);
                ti->saved = false;
                break;
            }
            if (m.actor_physics && target->props)
                target->props[m.actor_physics->offset] = kPhysInterpolating;
            if (!ti->saved) save_actor(nullptr, ti);
        }
        break;
    }
    case TrackFocus: {  // 0x01214e60
        float focus = eval_curve(m.pos, time, float_at(ti->track, m.curve_tension));
        if (!(focus >= .1f)) focus = .1f;
        world_.event_parms(player_display(), "SetFocusDistance", [&](Function* fn, uint8_t* args) {
            for (Property* p : fn->own_props)
                if (p->pk == PropKind::Float) { std::memcpy(args + p->offset, &focus, 4); break; }
        });
        break;
    }
    case TrackFade:
        if (auto* player = world_.local_player()) {
            me_track_camera_fade(world_, player->controller(), eval_curve(m.pos, time, float_at(ti->track, m.curve_tension)));
            ti->saved = true;
        }
        break;
    case TrackFloatProp:
        if (ti->prop) {
            const float v = eval_curve(m.pos, time, float_at(ti->track, m.curve_tension));
            uint8_t* to = ti->holder->props + ti->prop->offset;
            if (ti->prop->pk == PropKind::Float) {
                std::memcpy(to, &v, 4);
            } else if (ti->prop->pk == PropKind::Byte) {
                *to = uint8_t(std::lround(double(v)));
            } else if (ti->prop->pk == PropKind::Int) {
                int32_t i = int32_t(std::lround(double(v)));
                std::memcpy(to, &i, 4);
            } else if (ti->prop->pk == PropKind::Bool) {
                bool_set(ti->prop, to, v != 0.f);
            }
            world_.stored(ti->holder, ti->prop);
        }
        break;
    case TrackVectorProp:
        if (ti->prop && ti->prop->pk == PropKind::Struct) {
            Vec3 v = eval_curve_vec(m.pos, time, float_at(ti->track, m.curve_tension));
            Property* x = m.dest_x;
            Property* y = m.dest_y;
            Property* z = m.dest_z;
            uint8_t* to = ti->holder->props + ti->prop->offset;
            if (x) std::memcpy(to + x->offset, &v.x, 4);
            if (y) std::memcpy(to + y->offset, &v.y, 4);
            if (z) std::memcpy(to + z->offset, &v.z, 4);
            world_.stored(ti->holder, ti->prop);
        }
        break;
    case TrackColorProp:
    case TrackLinearColorProp:
        if (ti->prop && ti->prop->pk == PropKind::Struct) {
            Vec3 v = eval_curve_vec(m.pos, time, float_at(ti->track, m.curve_tension));
            Property* r = m.dest_x;
            Property* g = m.dest_y;
            Property* b = m.dest_z;
            uint8_t* base = ti->holder->props + ti->prop->offset;
            if (r && r->pk == PropKind::Byte) {
                Property* a = prop_of(struct_of(ti->prop), "A");
                base[r->offset] = me_colour_byte(v.x);
                if (g) base[g->offset] = me_colour_byte(v.y);
                if (b) base[b->offset] = me_colour_byte(v.z);
                if (a) base[a->offset] = 255;
            } else if (r) {
                std::memcpy(base + r->offset, &v.x, 4);
                if (g) std::memcpy(base + g->offset, &v.y, 4);
                if (b) std::memcpy(base + b->offset, &v.z, 4);
            }
        }
        break;
    // 0x00e42b70 and 0x00e42cb0: the actor of the group holds the instance. It keeps the last value.
    case TrackFloatMaterial:
    case TrackVectorMaterial:
        if (Object* instance = actor->is_a(lk_.find_class("Engine.MaterialInstanceActor")) ? world_.get_object(actor, "MatInst") : nullptr) {
            const Name parameter = get_name(ti->track, "ParamName");
            const bool scalar = ti->kind == TrackFloatMaterial;
            const float tension = float_at(ti->track, m.curve_tension);
            const Vec3 v = scalar ? Vec3{eval_curve(m.pos, time, tension)} : eval_curve_vec(m.pos, time, tension);
            const float color[4] = {v.x, v.y, v.z, 1.f};
            world_.event_parms(instance, scalar ? "SetScalarParameterValue" : "SetVectorParameterValue", [&](Function* fn, uint8_t* p) {
                if (auto* field = prop_of(fn, "ParameterName")) std::memcpy(p + field->offset, &parameter, sizeof parameter);
                if (auto* field = prop_of(fn, "Value")) std::memcpy(p + field->offset, color, scalar ? 4 : 16);
            }, {}, true);
        }
        break;
    case TrackFloatParticle:  // 0x00e42b00
        if (Object* system = actor->is_a(lk_.find_class("Engine.Emitter")) ? world_.get_object(actor, "ParticleSystemComponent") : nullptr) {
            const float v = eval_curve(m.pos, time, float_at(ti->track, m.curve_tension));
            if (auto* life = world_.particle_life()) life->set_parameter(system, get_name(ti->track, "ParamName"), 1, &v);
        }
        break;
    case TrackToggle: {
        // 0x00e418b0: only when the time goes on. The key that rules is asked again at each update, so particles
        // that have finished start again as long as the action plays.
        if (jump || time <= prev || !m.keys || !m.key_time || !m.key_action || m.key_stride <= 0) break;
        const auto* keys = reinterpret_cast<const ScriptArray*>(ti->track->props + m.keys->offset);
        const auto at = [&](int32_t i) { return static_cast<const uint8_t*>(keys->data) + size_t(i) * size_t(m.key_stride); };
        const int32_t rules = matinee_key_before(keys->data ? keys->num : 0, time, [&](int32_t i) {
            float t;
            std::memcpy(&t, at(i) + m.key_time->offset, 4);
            return t;
        });
        if (rules >= 0) particle_set_active(vm_, world_.get_object(actor, "ParticleSystemComponent"), at(rules)[m.key_action->offset] == 1);  // ETTA_On
        break;
    }
    case TrackFace:
        update_face(*ti, time, jump);
        break;
    case TrackVisibility:
    case TrackEvent:
        fire_events(play, gi, ti, time, prev, jump, include_prev);
        break;
    default:
        break;
    }
}

// 0x00e49e90. A key starts its clip once, when the scene comes to it, and a jump starts none.
void Matinee::update_face(TrackInst& ti, float time, bool jump) {
    if (faces_still) return;
    const float last = std::exchange(ti.face_last, time);
    if (!(time > last) || jump || !world_.is_live(ti.actor)) return;
    const auto keys = apt::property(ti.track, "FaceFXSeqs");
    const auto start = [&](int32_t i) { return keys.element(i).field("StartTime").as<float>(PropKind::Float); };
    const auto key_at = [&](float at) {  // 0x00e43050, which takes a key at this very time
        int32_t i = keys.array().num;
        while (--i >= 0 && !(start(i) <= at)) {}
        return i;
    };
    const int32_t before = key_at(last), now = key_at(time);
    if (now < 0 || (now == before && !ti.face_first)) return;
    const auto text = [&](int32_t i, const char* field) { return str_get(keys.element(i).field(field).as<ScriptArray>(PropKind::Str)); };
    const auto group = text(now, "FaceFXGroupName"), clip = text(now, "FaceFXSeqName");
    const bool other = before < 0 || text(before, "FaceFXGroupName") != group || text(before, "FaceFXSeqName") != clip || start(before) != start(now);
    const bool starts = other || (ti.face_first && !clip.empty());
    ti.face_first = false;
    if (!starts) return;
    animtree_faces(lk_).play(world_.get_object(ti.actor, "SkeletalMeshComponent"), nullptr, clip, group);
}

// 0x00e41f70. A key on the new position waits for the next update; one at the very end does not.
bool matinee_event_due(float key, float last, float now, float length, bool reverse, bool jump,
                       bool forwards, bool backwards, bool jumping) {
    constexpr float kPast = 1e-4f;
    if (jump && (!jumping || reverse)) return false;
    if (reverse) return backwards && key > (now == 0.f ? now - kPast : now) && key <= last;
    return (forwards || (jumping && jump)) && key >= last && key < (now == length ? now + kPast : now);
}

void Matinee::fire_events(Play* play, GroupInst* gi, TrackInst* ti, float time, float prev,
                          bool jump, bool include_prev) {
    (void)gi;
    if (!ti->track || !ti->track->props) return;
    const TrackMeta& m = ti->meta;
    Object* actor = ti->actor;
    const bool forward = time >= prev;
    auto key_time = [&](const uint8_t* e, Property* tp) {
        float t = 0;
        if (tp) std::memcpy(&t, e + tp->offset, 4);
        return t;
    };
    if (ti->kind == TrackEvent) {
        if (!m.keys || !m.key_time || !m.key_name || m.key_stride <= 0) return;
        // InterpTrackEvent admits a seek only during forward playback and
        // only if both authored forward flags are enabled.
        if (jump && lk_.profile() != GameProfile::MirrorsEdge && (!forward || (play->playing && play->reverse) ||
                     !bool_at(ti->track, m.fire_jump_fwd)))
            return;
        const bool fire_fwd = bool_at(ti->track, m.fire_fwd);
        const bool fire_back = bool_at(ti->track, m.fire_back);
        auto* arr = reinterpret_cast<ScriptArray*>(ti->track->props + m.keys->offset);
        const bool pc = lk_.profile() == GameProfile::MirrorsEdge;
        for (int32_t i = 0; arr->data && i < arr->num; ++i) {
            const uint8_t* e =
                static_cast<const uint8_t*>(arr->data) + size_t(i) * size_t(m.key_stride);
            const float t = key_time(e, m.key_time);
            if (pc) {
                if (!matinee_event_due(t, prev, time, play->length, play->reverse, jump, fire_fwd, fire_back,
                                       bool_at(ti->track, m.fire_jump_fwd))) continue;
                Name n;
                std::memcpy(&n, e + m.key_name->offset, sizeof n);
                if (!n.none()) notify_event(play, names().str(n));
                continue;
            }
            const bool hit = forward ? ((t > prev || (include_prev && t == prev)) && t <= time)
                                     : ((t < prev || (include_prev && t == prev)) && t >= time);
            if (!hit) continue;
            if (forward && !fire_fwd) continue;
            if (!forward && !fire_back) continue;
            Name n;
            std::memcpy(&n, e + m.key_name->offset, sizeof n);
            if (!n.none()) notify_event(play, names().str(n));
        }
    } else if (ti->kind == TrackVisibility && actor) {
        if (!m.keys || !m.key_time || !m.key_action || m.key_stride <= 0) return;
        auto* arr = reinterpret_cast<ScriptArray*>(ti->track->props + m.keys->offset);
        for (int32_t i = 0; arr->data && i < arr->num; ++i) {
            const uint8_t* e =
                static_cast<const uint8_t*>(arr->data) + size_t(i) * size_t(m.key_stride);
            const float t = key_time(e, m.key_time);
            const bool hit = forward ? ((t > prev || (include_prev && t == prev)) && t <= time)
                                     : ((t < prev || (include_prev && t == prev)) && t >= time);
            if (!hit) continue;
            const uint8_t a = e[m.key_action->offset];
            if (a == 0) {
                if (m.actor_hidden) bool_set(m.actor_hidden, actor->props + m.actor_hidden->offset, true);
            } else if (a == 1) {
                if (m.actor_hidden) bool_set(m.actor_hidden, actor->props + m.actor_hidden->offset, false);
            } else if (a == 2) {
                if (m.actor_hidden)
                    bool_set(m.actor_hidden, actor->props + m.actor_hidden->offset,
                             !bool_get(m.actor_hidden, actor->props + m.actor_hidden->offset));
            }
        }
    }
}

void Matinee::notify_event(Play* play, const std::string& name) {
    bases_may_change();
    // InterpTrackEvent names the owning SeqAct_Interp output (for example
    // Sound_Violinist), not a global SeqEvent_RemoteEvent with the same name.
    if (play && play->op && kismet_.activate_named_output_link(play->op, name)) {
        ++events_fired_;
        trace("matinee event \"" + name + "\"");
    } else {
        note("matinee-event:" + name,
             "Matinee: event track \"" + name + "\" has no enabled matching output on its action");
    }
}

void Matinee::call_actor_event(Object* actor, const char* name) {
    if (actor) {
        bases_may_change();
        world_.event(actor, name);
    }
}

// ---------------------------------------------------------------------------
// Natives
// ---------------------------------------------------------------------------
void Matinee::checkpoint_capture(Object* op, CheckpointWriter& w) const {
    const auto it = plays_.find(op);
    w.byte(it != plays_.end());
    if (it == plays_.end()) return;
    const auto& p = it->second;
    w.real(p.position); w.real(p.prev_position);
    w.byte(p.playing | (p.paused << 1) | (p.reverse << 2) | (p.looping << 3) |
           (p.finished << 4) | (p.include_initial_position << 5) | (p.ended << 6) | (p.no_scene << 7));
    uint32_t count = 0;
    for (const auto& group : p.groups) count += uint32_t(group.tracks.size());
    w.word(count);
    for (const auto& group : p.groups) for (const auto& track : group.tracks) {
        w.text(track.track->path());
        w.byte(track.saved | (track.prop_saved << 1) | (track.saved_hidden << 2));
        w.byte(track.saved_physics);
        w.real(track.saved_loc.x); w.real(track.saved_loc.y); w.real(track.saved_loc.z);
        w.word(track.saved_rot.pitch); w.word(track.saved_rot.yaw); w.word(track.saved_rot.roll);
        w.real(track.saved_float);
        w.real(track.saved_vec.x); w.real(track.saved_vec.y); w.real(track.saved_vec.z);
    }
}

void Matinee::checkpoint_restore(Object* op, CheckpointReader& r) {
    if (!r.byte()) return;
    const auto pos = r.real(), prev = r.real();
    const auto flags = r.byte();
    Play* play = nullptr;
    // Shared group tracks repeat their path once per actor in capture order.
    std::unordered_map<Object*, std::deque<TrackInst*>> tracks;
    if (op) {
        play = &plays_[op];
        init_play(op, play);
        play->position = pos; play->prev_position = prev;
        play->playing = flags & 1;
        play->paused = flags & 2;
        play->reverse = flags & 4;
        play->looping = flags & 8;
        play->finished = flags & 16;
        if (play->playing) start_director(*play);
        play->include_initial_position = flags & 32;
        play->ended = flags & 64;
        play->no_scene = flags & 128;
        play->active = lk_.profile() == GameProfile::MirrorsEdge;  // only what is active is in the save
        if (play->active) store(*play);
        set_bool(op, "bIsPlaying", play->playing);
        set_bool(op, "bPaused", play->paused);
        for (auto& group : play->groups) for (auto& track : group.tracks)
            tracks[track.track].push_back(&track);
    }
    for (auto n = r.count(8192); n; --n) {
        const auto path = r.text();
        const auto state = r.byte(), physics = r.byte();
        const Vec3 loc{r.real(), r.real(), r.real()};
        const Rot3 rot{int32_t(r.word()), int32_t(r.word()), int32_t(r.word())};
        const auto scalar = r.real();
        const Vec3 vec{r.real(), r.real(), r.real()};
        const auto it = tracks.find(lk_.find(path));
        if (it == tracks.end() || it->second.empty()) continue;
        auto& t = *it->second.front();
        it->second.pop_front();
        t.saved = state & 1; t.prop_saved = state & 2; t.saved_hidden = state & 4;
        t.saved_physics = physics;
        t.saved_loc = loc; t.saved_rot = rot;
        t.saved_float = scalar; t.saved_vec = vec;
    }
    // Track instances are bound again, without activating the action or
    // delivering historical event/audio keys.
}

bool matinee_skip_place(float position, float length, float* place) {
    *place = length - .01f;
    return position < *place;
}

bool Matinee::skippable_cutscenes(bool skip, bool* seeked) {
    // TdPlayerController 0x011c3850 / 0x011c3910. A standalone world
    // accepts both server and client-only actions, including paused plays.
    std::vector<std::pair<Object*, float>> seeks;
    for (auto* op : ordered_plays()) {
        const auto& play = plays_.at(op);
        if (!play.playing || !get_bool(op, "bIsSkippable")) continue;
        if (!skip) return true;
        float end;
        if (matinee_skip_place(play.position, play.length, &end)) seeks.emplace_back(op, end);
    }
    if (seeked) *seeked = !seeks.empty();
    engine_event("skip_input");
    // A seek can activate other actions. Don't retain a play iterator.
    for (const auto& [op, end] : seeks) {
        engine_event("matinee_seek", op);
        set_position(op, end, true);
    }
    return false;  // SkipCutscene returns false even when it did seek.
}

void Matinee::advance_for_skip(Object* op, float threshold) {
    const auto it = plays_.find(op);
    if (it == plays_.end()) return;
    const auto& play = it->second;
    if (!play.playing || !play.data || play.groups.empty()) return;
    const float end = play.length - .1f;
    if (play.position >= threshold && play.position < end) {
        if (lk_.profile() == GameProfile::MirrorsEdge)
            if (auto* audio = audio_instance(vm_)) audio->invalidate_captions();
        set_position(op, end, true);
        trace("matinee skip " + label(op));
    }
}

void Matinee::set_position(Object* op, float position, bool jump) {
    auto it = plays_.find(op);
    if (it == plays_.end()) {
        Play& p = plays_[op];
        init_play(op, &p);
        it = plays_.find(op);
    }
    Play& p = it->second;
    if (!p.data) return;
    if (position < 0.f) position = 0.f;
    if (p.length > 0.f && position > p.length) position = p.length;
    // SeqAct_Interp.Reset rewinds even completed actions with
    // SetPosition(0, false). Treat a backwards seek outside reverse playback
    // as a jump so it cannot re-fire e.g. SP00's time-zero attachment.
    if (position < p.position && !(p.playing && p.reverse) && lk_.profile() != GameProfile::MirrorsEdge) jump = true;
    update_tracks(&p, position, p.position, jump);
    // A seek is no way that the mover went. The PC has no such case (0x00ef9870 divides the whole jump by one tick).
    for (auto& mover : movers_)
        if (mover.frame == kismet_.frame()) mover.from = actor_loc(mover.actor);
    p.include_initial_position = false;
    p.prev_position = p.position;
    p.position = position;
    mset_float(op, MoPosition, p.position);
    trace("matinee set position " + std::to_string(position) + " " + label(op));
}

void Matinee::add_player_to_director_tracks(Object* op, Object* pc) {
    (void)pc;
    note("matinee-director-player",
         "Matinee: AddPlayerToDirectorTracks needs the camera/viewport system; the call is counted "
         "and dropped");
    divergences_["director player binding"]++;
    trace("matinee director player " + label(op));
}

int Matinee::playing() const {
    int n = 0;
    for (const auto& kv : plays_)
        if (kv.second.playing && !kv.second.paused) ++n;
    return n;
}

size_t Matinee::latent_count() const {
    size_t n = 0;
    for (const auto& kv : plays_)
        if ((kv.second.playing || kv.second.paused) && kv.second.data) ++n;
    return n;
}

void Matinee::note(const std::string& key, const std::string& text) {
    if (log_once_[key]++ == 0) log_.push_back(text);
}

void Matinee::trace(const std::string& text) { kismet_.trace_line(text); }

std::string Matinee::summary_line() const {
    return "matinee: " + std::to_string(plays_.size()) + " interp(s), " +
           std::to_string(starts_) + " start(s), " + std::to_string(playing()) + " playing, " +
           std::to_string(completions_) + " completed, " + std::to_string(reversals_) +
           " reversed, " + std::to_string(events_fired_) + " event(s), " +
           std::to_string(loops_) + " loop wrap(s), " + std::to_string(latent_count()) +
           " latent";
}

void Matinee::print_summary() const {
    std::printf("matinee: %llu interp(s), %d start(s), %d playing, %d completed, %d reversed, %d "
                "event(s), %d loop wrap(s), %llu latent\n",
                static_cast<unsigned long long>(plays_.size()), starts_, playing(), completions_,
                reversals_, events_fired_, loops_,
                static_cast<unsigned long long>(latent_count()));
    if (!track_classes_.empty()) {
        std::vector<std::pair<int, std::string>> rows;
        for (const auto& kv : track_classes_) rows.emplace_back(kv.second, kv.first);
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first > b.first;
            return a.second < b.second;
        });
        std::printf("matinee tracks:");
        for (const auto& r : rows) std::printf(" %s %d;", r.second.c_str(), r.first);
        std::printf("\n");
    }
    for (const std::string& l : log_) std::printf("  | %s\n", l.c_str());
}


void Matinee::visit_objects(const std::function<void(Object*)>& visit) const {
    for (const auto& [op, play] : plays_) {
        // A destroyed actor leaves its group, as when its level leaves.
        visit(play.director);
        visit(play.view_before);
        for (const auto& group : play.groups) visit(group.anim_control);
    }
}

void Matinee::remove_level(const ObjectSet& removed) {
    movers_.erase(std::remove_if(movers_.begin(), movers_.end(), [&](const Mover& m) { return removed.count(m.actor); }), movers_.end());
    invalidate_base_cache();
    for (auto it = anim_channels_.begin(); it != anim_channels_.end();) {
        if (removed.count(it->first)) it = anim_channels_.erase(it);
        else {
            if (removed.count(it->second.op) || removed.count(it->second.track)) it->second = {};
            ++it;
        }
    }
    for (auto* op : ordered_plays()) {
        auto it = plays_.find(op);
        if (it == plays_.end()) continue;
        auto& p = it->second;
        bool discard = removed.count(p.op) || removed.count(p.data) ||
                       (p.director && removed.count(p.director));
        for (const auto& lane : p.sounds) discard |= removed.count(lane.track) != 0;
        for (const auto& gi : p.groups) {
            discard |= removed.count(gi.group) != 0 || (gi.anim_control && removed.count(gi.anim_control));
            for (const auto& ti : gi.tracks) discard |= removed.count(ti.track) != 0;
        }
        if (discard) {
            stop_sounds(&p, false);
            end_fades(p);
            // Her view does not stay on the camera of a scene that is gone.
            if (p.view_before && !removed.count(directed_player)) {
                if (removed.count(p.view_before)) p.view_before = directed_player;
                end_direct_view(p);
            }
            if (p.director)
                directors_.erase(std::remove(directors_.begin(), directors_.end(), &p), directors_.end());
            plays_.erase(it);
        }
        else {
            if (removed.count(p.view_before)) p.view_before = nullptr;
            for (auto& gi : p.groups) {
                if (removed.count(gi.actor)) gi.actor = nullptr;
                for (auto& ti : gi.tracks) if (removed.count(ti.actor)) ti.actor = nullptr;
            }
        }
    }
}

}  // namespace amr
