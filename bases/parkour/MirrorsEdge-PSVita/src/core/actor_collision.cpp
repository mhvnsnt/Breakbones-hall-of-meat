// Actor-to-actor collision: primitives, touch/volume pass and actor traces
// (actor_collision.h). The engine names this file follows are in
// docs/ENGINE_NATIVES.md: AActor::Touch/UnTouch/PostTouch/Bump,
// AActor::EncroachingOn/EncroachedBy, AActor::TouchingActors, Volume.Encompasses,
// ActorEnteredVolume/ActorLeavingVolume, PhysicsVolumeChange,
// SeqEvent_Touch.CheckTouchActivate/CheckUnTouchActivate.
#include "frame_timers.h"
#include "actor_collision.h"
#include "cylinder_check.h"
#include "hull_check.h"
#include "me_trace.h"
#include "animtree.h"
#include "particle_source.h"
#include "ue_math.h"
#include "movement.h"

#include "perf.h"

#include <algorithm>
#include <array>
#include <memory>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "kismet.h"
#include "linker.h"
#include "movement.h"
#include "names.h"
#include "package.h"
#include "props.h"
#include "stream.h"
#include "world.h"
#include "detmath.h"
#include "host_checks.h"

namespace amr {
bool me_skel_slow = std::getenv("ME_SKEL_SLOW") != nullptr;
bool skel_ray_slow = std::getenv("ME_SKEL_RAY_SLOW") != nullptr;
const bool box_touch = std::getenv("ME_BOX_TOUCH") != nullptr;  // the touches of before, to compare
const bool square_cylinders = std::getenv("ME_SQUARE_CYLINDERS") != nullptr;  // only pawns and scripts met a round one before
const bool square_destination = std::getenv("ME_SQUARE_DESTINATION") != nullptr;  // a teleport looked at boxes only before
bool skel_bots_only = std::getenv("ME_SKEL_BOTS_ONLY") != nullptr;
bool skel_bodies_slow = std::getenv("ME_SKEL_BODIES_SLOW") != nullptr;
bool skel_ball_slow = std::getenv("ME_SKEL_BALL_SLOW") != nullptr;
bool actor_scan_slow = std::getenv("ME_ACTOR_SCAN_SLOW") != nullptr;
uint64_t touch_index_builds = 0;
bool check_level_index = std::getenv("ME_CHECK_LEVEL_INDEX") != nullptr;
bool touch_gates_slow = std::getenv("ME_TOUCH_GATES_SLOW") != nullptr;
bool destinations_slow = std::getenv("ME_DESTINATIONS_SLOW") != nullptr;
bool particle_scan_slow = std::getenv("ME_PARTICLE_SCAN_SLOW") != nullptr;
bool trace_lists_slow = std::getenv("ME_TRACE_LISTS_SLOW") != nullptr;
uint64_t trace_list_visits = 0;

const std::array<float, 7>* retained_actor_brush_bounds(const Object* model) {
    if (!model || !model->package || model->export_index < 0) return nullptr;
    const auto& bounds = model->package->actor_brush_bounds_;
    const auto it = bounds.find(size_t(model->export_index));
    return it == bounds.end() ? nullptr : &it->second;
}

namespace {

constexpr float kTiny = 1e-4f;

Vec3 vsub(const Vec3& a, const Vec3& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 vadd(const Vec3& a, const Vec3& b) { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 vmul(const Vec3& a, float s) { return Vec3{a.x * s, a.y * s, a.z * s}; }

// Class layouts and ancestry are immutable after linking. Bind the collision
// fields once, but read their values on every query: scripts may change flags,
// components, sizes and transforms between two traces in the same frame.
enum FieldId {
    Location, BlockActors, CollideActors, Hidden, WorldGeometry,
    CollisionComponent, CollisionCylinder, CylinderComponent,
    CollisionRadius, CollisionHeight, BoxExtent, Brush, Touching,
    Owner, CollideWorld, ProjTarget, IgnoreEncroachers, BlockedByInstigator, CollideAsEncroacher,
    IgnoreRigidBodyPawns, PawnsOnly, Physics, Instigator, ComponentBlocksActors, ComponentCollides,
    BlockZeroExtent, BlockNonZeroExtent, ControllerPawn, Base, SkipAliceBlock, SkipNPCBlock,
    BlockingDesiredNPC, SkipDesiredVolumeBlock, PawnController, IsPlayer, BlockNPCOnly,
    Health, IgnoreAIBlocking, MovementState, BrushComponent, BrushAggGeom,
    Rotation, DrawScale, DrawScale3D, PrePivot, PainCausing, Stationary,
    IgnoreForAITraces, TransparentToAI, BoneName, ActorCylinder, ActorComponents, FieldCount
};
enum ClassId {
    StaticMesh, BrushComp, CylinderComp, BoxComp, StreamingVolume, Pawn, Controller,
    InterpActor, BrushActor, DynamicBlockingVolume, BlockingVolume, TriggerPawnsOnly,
    KActor, KAsset, KActorFromStatic, PlayerController, Projectile, Vehicle, AlicePawn, KynapseExclusionVolume,
    TdAIPawnBlocking, TdAIBlocking, TdAIKeepMoving, TdCoverGroup, TdPathLimits, TdBot, TdScout, TdPawnClass, TdPlayer, ClassCount
};
struct CollisionClass {
    Property* fields[FieldCount]{};
    bool types[ClassCount]{};
    bool volume_touch = false;
};
std::unordered_map<Class*, CollisionClass> g_collision_classes;
// Avoid a hash-table bucket division on ARM for alternating actor/component
// classes. Collisions only miss this small front cache; the owning map below
// still compares full class pointers and retains all bindings.
struct ClassEntry { Class* cls = nullptr; const CollisionClass* access = nullptr; };
ClassEntry g_class_cache[128];

uint64_t g_collision_generation = 0;

void clear_collision_classes() {
    for (ClassEntry& e : g_class_cache) e = ClassEntry{};
    g_collision_classes.clear();
}

ClassEntry& class_entry(Class* cls) {
    const uintptr_t key = reinterpret_cast<uintptr_t>(cls);
    return g_class_cache[((key >> 4) ^ (key >> 12)) & 127];
}

CollisionClass make_collision_class(Class* cls);

[[gnu::cold, gnu::noinline]] const CollisionClass& bind_collision_class(Class* cls) {
    // A destroyed linker frees its classes; a new one can reuse those
    // addresses with another layout, so its bindings must not survive.
    if (g_collision_generation != class_generation()) {
        clear_collision_classes();
        g_collision_generation = class_generation();
    }
    auto it = g_collision_classes.find(cls);
    if (it == g_collision_classes.end()) {
        it = g_collision_classes.emplace(cls, make_collision_class(cls)).first;
    }
    class_entry(cls) = {cls, &it->second};  // unordered_map references survive rehash.
    return it->second;
}

CollisionClass make_collision_class(Class* cls) {
    CollisionClass access;
    static const char* const fields[] = {
        "Location", "bBlockActors", "bCollideActors", "bHidden", "bWorldGeometry",
        "CollisionComponent", "CollisionCylinder", "CylinderComponent",
        "CollisionRadius", "CollisionHeight", "BoxExtent", "Brush", "Touching",
        "Owner", "bCollideWorld", "bProjTarget", "bIgnoreEncroachers", "bBlockedByInstigator",
        "bCollideAsEncroacher", "bIgnoreRigidBodyPawns", "bPawnsOnly", "Physics", "Instigator",
        "BlockActors", "CollideActors", "BlockZeroExtent", "BlockNonZeroExtent", "Pawn", "Base",
        "bSkipBlockingCheckWithAlice", "bSkipBlockingCheckWithOtherNPC",
        "bBlockingDesiredNPC", "bSkipBlockingCheckWithDesiredBlockingVolumn", "Controller", "bIsPlayer", "bBlockNPCOnly",
        "Health", "bIgnoreAIPawnBlockingVolumes", "MovementState", "BrushComponent", "BrushAggGeom",
        "Rotation", "DrawScale", "DrawScale3D", "PrePivot", "bPainCausing", "bStationary",
        "bIgnoreForAITraces", "bIsTransparentToPlayerAndAI", "BoneName",
        "ActorCylinderComponent", "Components"
    };
    static const char* const classes[] = {
        "StaticMeshComponent", "BrushComponent", "CylinderComponent", "BoxComponent",
        "LevelStreamingVolume", "Pawn", "Controller", "InterpActor", "Brush",
        "DynamicBlockingVolume", "BlockingVolume", "Trigger_PawnsOnly", "KActor", "KAsset",
        "KActorFromStatic", "PlayerController", "Projectile", "Vehicle", "AlicePawn", "KynapseExclusionVolume",
        "TdAIPawnBlockingVolume", "TdAIBlockingVolume", "TdAIKeepMovingVolume",
        "TdCoverGroupVolume", "TdPathLimitsVolume", "TdBotPawn", "TdScout",
        "TdPawn", "TdPlayerPawn"
    };
    for (int i = 0; i < Owner; ++i)
        access.fields[i] = cls->find_prop(names().make(fields[i]));
    // A lookup for an optional trace flag or class must not add a name
    // before a streamed package introduces it.
    for (int i = Owner; i < FieldCount; ++i) {
        const uint32_t index = names().find(fields[i]);
        if (index != UINT32_MAX) access.fields[i] = cls->find_prop(Name{index});
    }
    for (int i = 0; i < ClassCount; ++i) {
        const Name n{i < Pawn ? names().intern(classes[i]) : names().find(classes[i])};
        for (const Class* k = cls; k; k = k->super_class())
            if (k->name == n) { access.types[i] = true; break; }
    }
    // A Volume subclass can override Touch without deriving from
    // TriggerVolume. Don't count Actor's generic event declaration.
    const Name touch{names().find("Touch")}, volume{names().find("Volume")};
    for (auto* k = cls; k; k = k->super_class()) {
        if (k->name == volume) break;
        if (k->funcs.count(name_key(touch))) {
            access.volume_touch = true;
            break;
        }
    }
    return access;
}

// Thousands of calls per tick: the hit stays small enough to inline.
inline const CollisionClass& collision_class(Class* cls) {
    const ClassEntry& entry = class_entry(cls);
    if (entry.cls == cls && entry.access && g_collision_generation == class_generation()) return *entry.access;
    return bind_collision_class(cls);
}

Property* own_prop(const Object* o, FieldId name) {
    return o && o->cls ? collision_class(o->cls).fields[name] : nullptr;
}

// Equivalent to apt::property for a bound field. Only cache the layout:
// the property block and nested array storage are read on every probe.
apt::Value live_field(const Object* object, FieldId id) {
    const auto* p = own_prop(object, id);
    return {p, p && object->props ? object->props + p->offset : nullptr};
}

bool bool_prop(const Object* o, const Property* p) {
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}

bool bool_prop(const Object* o, FieldId name) {
    return bool_prop(o, own_prop(o, name));
}

float float_prop(Object* o, const Property* p, float def) {
    float v = def;
    if (p && p->pk == PropKind::Float && o->props && p->size() >= 4)
        std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

Object* object_prop(const Object* o, const Property* p) {
    Object* v = nullptr;
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

Object* object_prop(const Object* o, FieldId name) {
    return object_prop(o, own_prop(o, name));
}

bool has_class(Object* o, Class* c) {
    if (!o || !o->cls || !c) return false;
    for (Class* k = o->cls; k; k = k->super_class())
        if (k == c) return true;
    return false;
}

// Class-name checks preserve the old ancestry/name semantics, bound once.
bool class_contains(const Object* o, ClassId type) {
    return o && o->cls && collision_class(o->cls).types[type];
}

// ---------------------------------------------------------------------------
// Model bounds: the FBoxSphereBounds at the start of a UModel's native tail.
// Layout per docs/COLLISION.md: an instance body has [template record]
// [NetIndex][tag list] and then the 28-byte bounds (origin, extent, radius).
// ---------------------------------------------------------------------------
bool finite3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

VolumeModelBounds model_bounds(Object* model) {
    if (const auto* b = retained_actor_brush_bounds(model))
        return {true, {(*b)[0], (*b)[1], (*b)[2]}, {(*b)[3], (*b)[4], (*b)[5]}, (*b)[6]};
    VolumeModelBounds out;
    if (!model || !model->package || model->export_index < 0) return out;
    Package& pkg = *model->package;
    Reader r = pkg.export_reader(size_t(model->export_index));
    if (!r.ok() || r.size() < 28) return out;
    std::vector<uint8_t> owned;
    const uint8_t* data = r.data();
    size_t size = r.size();
    if (r.loaded() < r.size()) {
        owned.resize(r.size());
        const auto& ex = pkg.exports()[size_t(model->export_index)];
        if (!pkg.read_range(uint64_t(ex.serial_offset), owned.data(), owned.size())) return out;
        data = owned.data();
        size = owned.size();
    }
    // The subobject template record shifts the NetIndex/tag list; try the
    // aligned candidates the instance layer accepts (4/8/12/16/20/24 bytes)
    // and keep the first whose tag list terminates in a plausible bounds.
    for (size_t base : {size_t(0), size_t(4), size_t(8), size_t(12), size_t(16), size_t(20),
                        size_t(24)}) {
        Reader t(data, size, pkg.summary().big_endian());
        if (base + 4 > size) continue;
        t.seek(base + 4);  // NetIndex (4) then the tag list
        size_t end = 0;
        bool terminated = false;
        for (int guard = 0; guard < 512; ++guard) {
            const Name n = pkg.read_name(t);
            if (!t.ok()) break;
            if (n.none() && n.number == 0) {
                end = t.pos();
                terminated = true;
                break;
            }
            const Name type = pkg.read_name(t);
            if (!t.ok()) break;
            const int32_t tsize = t.i32();
            t.i32();  // array index
            if (!t.ok() || tsize < 0) break;
            const std::string tn = names().str(type);
            if (tn == "StructProperty") pkg.read_name(t);
            else if (tn == "BoolProperty") pkg.summary().read_bool_tag(t);
            else if (tn == "ByteProperty" && !pkg.summary().is_me()) pkg.read_name(t);
            if (!t.ok() || size_t(tsize) > t.remaining()) break;
            t.skip(size_t(tsize));
        }
        if (!terminated || end + 28 > size) continue;
        Reader b(data, size, pkg.summary().big_endian());
        b.seek(end);
        Vec3 origin{b.f32(), b.f32(), b.f32()};
        Vec3 extent{b.f32(), b.f32(), b.f32()};
        const float radius = b.f32();
        if (!b.ok() || !finite3(origin) || !finite3(extent)) continue;
        if (!std::isfinite(radius) || radius <= 0.01f || radius > 1e7f) continue;
        const float longest = std::max(std::fabs(extent.x), std::max(std::fabs(extent.y), std::fabs(extent.z)));
        if (radius + 1.f < longest) continue;
        out.ok = true;
        out.origin = origin;
        out.extent = extent;
        out.radius = radius;
        return out;
    }
    return out;
}

// The world-space AABB of a model's bounds under the owning actor transform.
bool bounds_shape(Object* actor, const VolumeModelBounds& mb, ActorShape* out) {
    if (!mb.ok) return false;
    float m[16];
    float scale[3];
    collision_actor_transform(actor, m, scale);
    const float px = mb.origin.x * scale[0];
    const float py = mb.origin.y * scale[1];
    const float pz = mb.origin.z * scale[2];
    const Vec3 world_center{px * m[0] + py * m[4] + pz * m[8] + m[12],
                            px * m[1] + py * m[5] + pz * m[9] + m[13],
                            px * m[2] + py * m[6] + pz * m[10] + m[14]};
    const float ex = std::max(std::fabs(mb.extent.x), 0.5f) * std::fabs(scale[0]);
    const float ey = std::max(std::fabs(mb.extent.y), 0.5f) * std::fabs(scale[1]);
    const float ez = std::max(std::fabs(mb.extent.z), 0.5f) * std::fabs(scale[2]);
    out->kind = ActorShape::Kind::Bounds;
    out->location = world_center;
    out->half_extent = Vec3{std::fabs(m[0]) * ex + std::fabs(m[4]) * ey + std::fabs(m[8]) * ez,
                            std::fabs(m[1]) * ex + std::fabs(m[5]) * ey + std::fabs(m[9]) * ez,
                            std::fabs(m[2]) * ex + std::fabs(m[6]) * ey + std::fabs(m[10]) * ez};
    if (out->half_extent.x < 1.f && out->half_extent.y < 1.f && out->half_extent.z < 1.f) {
        out->half_extent = Vec3{mb.radius, mb.radius, mb.radius};
    }
    return true;
}

// ---------------------------------------------------------------------------
// Runtime state
// ---------------------------------------------------------------------------
// Key runtime touch and volume tables by (world generation, actor) so two live
// worlds sharing a Linker never clobber each other's pairs on shared actors.
using WorldActorKey = std::pair<uint32_t, Object*>;
std::map<WorldActorKey, std::set<Object*>> g_touching;  // (world, pawn) -> actors it touches
// A geometric overlap can survive SetCollision(false). Keep the reciprocal
// Touching state in the same node so a held contact needs no array scan.
using VolumeSet = std::map<Object*, bool>;
std::map<WorldActorKey, VolumeSet> g_volumes;

std::set<Object*>& tracked_touching(World& w, Object* pawn) {
    return g_touching[{w.generation(), pawn}];
}

VolumeSet& tracked_volumes(World& w, Object* pawn) {
    return g_volumes[{w.generation(), pawn}];
}

// Cooked physics setup geometry is shared by all instances of a mesh.
struct BodySet {
    float reach = -1.f;  // of the largest body, negative without a bound
    AnimTreeRuntime::Bodies bodies;
    std::vector<std::pair<Object*, Name>> names;  // of every body when the set was made

    // Is each body still tied to the bone it had?
    bool current() const {
        for (const auto& [setup, name] : names) {
            Name now;
            const auto* p = own_prop(setup, BoneName);
            if (p && p->pk == PropKind::Name && setup->props) std::memcpy(&now, setup->props + p->offset, sizeof now);
            if (now != name) return false;
        }
        return true;
    }
};
std::map<std::pair<Object*, Object*>, BodySet> g_body_sets;  // by asset and mesh

struct CachedVolumeShape {
    uint32_t world = 0;
    ActorShape shape;
    int32_t pivot_offset = -1;
    Vec3 pivot{};

    bool pivot_changed(Object* volume) const {
        return pivot_offset >= 0 && volume->props &&
               std::memcmp(&pivot, volume->props + pivot_offset, sizeof pivot) != 0;
    }
};
std::map<Object*, CachedVolumeShape, std::less<>> g_volume_shapes;    // static volume primitives
uint64_t g_volume_shape_generation = 0;           // bumped when a cached shape is dropped
uint64_t g_touch_epoch = 0;
// Eligibility changes from script stores and World setters (including
// Kismet ChangeCollision). Spatial data is watched separately.
uint64_t g_motion_write_epoch = 0;
uint64_t g_collision_stores = 0;  // stores into the fields that keep an actor out of every touch
bool g_collision_lent = false;    // one of them went to a function that may still run
Class* g_volume_class = nullptr;
Class* g_physics_volume_class = nullptr;
Class* g_trigger_volume_class = nullptr;
Class* g_checkpoint_volume_class = nullptr;
bool g_box_against_hull = false;  // Mirror's Edge: the overlap test of hull_box_overlap

void touching_add(Object* a, Object* b) {
    if (!a || !b || !a->props) return;
    Property* p = own_prop(a, Touching);
    if (!p || p->pk != PropKind::Array) return;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(a->props + p->offset);
    if (!inner || es <= 0) return;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* v = nullptr;
        if (arr->data) std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es),
                                   sizeof v);
        if (v == b) return;
    }
    array_resize(*arr, arr->num + 1, es);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(es), &b,
                sizeof b);
    note_reference(a, b);
}

bool touching_remove(Object* a, Object* b) {
    if (!a || !b || !a->props) return false;
    Property* p = own_prop(a, Touching);
    if (!p || p->pk != PropKind::Array) return false;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(a->props + p->offset);
    if (!inner || es <= 0 || !arr->data) return false;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* v = nullptr;
        std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof v);
        if (v != b) continue;
        const int32_t left = arr->num - i - 1;
        if (left > 0)
            std::memmove(static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es),
                         static_cast<uint8_t*>(arr->data) + size_t(i + 1) * size_t(es),
                         size_t(left) * size_t(es));
        array_resize(*arr, arr->num - 1, es);
        return true;
    }
    return false;
}

void fill_object(Function* fn, uint8_t* parms, const char* name, Object* value) {
    Property* p = fn->find_prop(names().make(name));
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
        std::memcpy(parms + p->offset, &value, sizeof value);
}

void fill_vec(Function* fn, uint8_t* parms, const char* name, const Vec3& value) {
    Property* p = fn->find_prop(names().make(name));
    if (p && p->pk == PropKind::Struct && p->size() >= 12)
        std::memcpy(parms + p->offset, &value, 12);
}

void send_touch(World& w, Object* actor, Object* other, const Vec3& normal, const char* event_name) {
    if (!actor) return;
    w.event_parms(actor, event_name, [&](Function* fn, uint8_t* p) {
        fill_object(fn, p, "Other", other);
        fill_object(fn, p, "OtherComp", other ? object_prop(other, CollisionComponent) : nullptr);
        fill_vec(fn, p, "HitLocation", other ? w.get_vec(other, "Location") : Vec3{});
        fill_vec(fn, p, "HitNormal", normal);
    });
}

Vec3 contact_normal(const ActorShape& a, const ActorShape& b) {
    // Direction from `a` to `b` on the plane of strongest overlap.
    const Vec3 d = vsub(b.location, a.location);
    const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
    if (ax >= ay && ax >= az) return Vec3{d.x < 0 ? -1.f : 1.f, 0.f, 0.f};
    if (ay >= az) return Vec3{0.f, d.y < 0 ? -1.f : 1.f, 0.f};
    return Vec3{0.f, 0.f, d.z < 0 ? -1.f : 1.f};
}

void notify_kismet(World& w, Object* originator, Object* instigator, bool begin) {
    if (Kismet* k = w.kismet()) k->notify_touch(originator, instigator, begin);
}

bool touching_has(Object* a, Object* b) {
    const auto* p = own_prop(a, Touching);
    if (!p || p->pk != PropKind::Array) return false;
    const auto& list = *reinterpret_cast<const ScriptArray*>(a->props + p->offset);
    const auto* items = static_cast<Object* const*>(list.data);
    return items && std::find(items, items + list.num, b) != items + list.num;
}

// PC 00B967E0: the one who moves touches the other, then the other touches him, unless the first script ended the
// pair. 00B966C0: the event of the level comes before the script, which may kill the visitor.
void begin_pair(World& w, Object* mover, Object* other, const Vec3& normal) {
    const auto begin = [&](Object* self, Object* who) {
        if (touching_has(self, who)) return true;
        notify_kismet(w, self, who, true);
        touching_add(self, who);
        send_touch(w, self, who, normal, "Touch");
        return w.is_live(self) && w.is_live(who) && touching_has(self, who);
    };
    if (begin(mover, other)) begin(other, mover);
}

// PC 00B93F10: the script of the mover, the events of the level of both, then the script of the other. Here both
// lists lose the pair first, so that a script that ends it again finds nothing.
void end_pair(World& w, Object* mover, Object* other) {
    const bool mine = touching_remove(mover, other), his = touching_remove(other, mover);
    if (mine) send_touch(w, mover, other, {}, "UnTouch");
    notify_kismet(w, mover, other, false);
    notify_kismet(w, other, mover, false);
    if (his) send_touch(w, other, mover, {}, "UnTouch");
}

bool mirrors_edge(World& w) { return w.linker().profile() == GameProfile::MirrorsEdge; }

void touch_begin(World& w, Object* pawn, Object* other, const ActorShape& ps,
                 const ActorShape& os) {
    tracked_touching(w, pawn).insert(other);
    if (mirrors_edge(w)) return begin_pair(w, pawn, other, vmul(contact_normal(ps, os), -1.f));
    touching_add(pawn, other);
    touching_add(other, pawn);
    const Vec3 n = contact_normal(ps, os);
    // The engine sends Touch to the touched actor first, then to the mover.
    send_touch(w, other, pawn, vmul(n, -1.f), "Touch");
    send_touch(w, pawn, other, n, "Touch");
    send_touch(w, other, pawn, vmul(n, -1.f), "PostTouch");
    notify_kismet(w, other, pawn, true);
    notify_kismet(w, pawn, other, true);
}

void touch_end(World& w, Object* pawn, Object* other, const ActorShape& ps,
               const ActorShape& os) {
    if (auto it = g_touching.find({w.generation(), pawn}); it != g_touching.end())
        it->second.erase(other);
    if (mirrors_edge(w)) return end_pair(w, pawn, other);
    touching_remove(pawn, other);
    touching_remove(other, pawn);
    const Vec3 n = contact_normal(ps, os);
    send_touch(w, other, pawn, vmul(n, -1.f), "UnTouch");
    send_touch(w, pawn, other, n, "UnTouch");
    notify_kismet(w, other, pawn, false);
    notify_kismet(w, pawn, other, false);
}

bool is_level_streaming_volume(Object* o) {
    return class_contains(o, StreamingVolume);
}

bool is_volume(Object* o) { return has_class(o, g_volume_class); }

void volume_begin(World& w, Object* pawn, Object* vol, Vec3 normal) {
    auto& inside = tracked_volumes(w, pawn);
    bool& paired = inside[vol];
    if (paired) return;
    paired = true; // Publish before Touch can cause a nested refresh.
    if (mirrors_edge(w)) return begin_pair(w, pawn, vol, normal);
    touching_add(pawn, vol);
    touching_add(vol, pawn);
    send_touch(w, vol, pawn, normal, "Touch");
    auto owner = g_volumes.find({w.generation(), pawn});
    if (owner == g_volumes.end()) return;
    auto it = owner->second.find(vol);
    if (it != owner->second.end() && it->second) notify_kismet(w, vol, pawn, true);
}

// End the pair that actually began, even if a script has disabled collision.
void volume_end(World& w, Object* pawn, Object* vol, bool leave = true, bool force = false) {
    bool paired = false;
    const auto owner = g_volumes.find({w.generation(), pawn});
    if (owner != g_volumes.end()) {
        auto& inside = owner->second;
        if (auto it = inside.find(vol); it != inside.end()) {
            paired = it->second;
            if (leave) inside.erase(it);
            else it->second = false;
        }
    }
    // Checkpoint scripts can write Touching directly. A destination snapshot
    // may also be stale after a nested UnTouch, so check both live arrays.
    if (!paired && !force) return;
    if (mirrors_edge(w)) {
        if (paired || touching_has(pawn, vol) || touching_has(vol, pawn)) end_pair(w, pawn, vol);
        return;
    }
    const bool removed_pawn = touching_remove(pawn, vol);
    const bool removed_volume = touching_remove(vol, pawn);
    if (!paired && !removed_pawn && !removed_volume) return;
    send_touch(w, vol, pawn, {}, "UnTouch");
    notify_kismet(w, vol, pawn, false);
}

// The actors UE3 gates on TRACE_Movers: InterpActor, and the rigid-body KActor
// and KAsset, which answer ShouldTrace with the same mover test
// (UnActor.cpp:3774, UnPhysActor.cpp:1165, UnPhysAsset.cpp:2852).
bool is_mover(const CollisionClass& cls) {
    return cls.types[InterpActor] || cls.types[KActor] || cls.types[KAsset];
}

// True when the actor's primitive is already in the level collision world: a
// placed StaticMeshComponent or a world-geometry brush. Those are reported by
// the world trace/sweep, not by the actor pass.
bool in_world_geometry(Object* o, const CollisionClass& cls) {
    if (bool_prop(o, cls.fields[WorldGeometry])) return true;
    const auto* comp = object_prop(o, cls.fields[CollisionComponent]);
    if (!comp || !comp->cls) return false;
    const auto& component_class = collision_class(comp->cls);
    return component_class.types[StaticMesh] || component_class.types[BrushComp];
}

bool in_world_geometry(Object* o) {
    return !o || (o->cls && in_world_geometry(o, collision_class(o->cls)));
}

// Segment vs axis-aligned box (slab test). `t` is the entry fraction and
// `normal` the face the segment enters through.
bool segment_box(const Vec3& start, const Vec3& end, const Vec3& center, const Vec3& half,
                 float* t, Vec3* normal) {
    const Vec3 d = vsub(end, start);
    float tmin = 0.f, tmax = 1.f;
    int axis = -1;
    float sign = 0.f;
    const float s[3] = {start.x, start.y, start.z};
    const float dir[3] = {d.x, d.y, d.z};
    const float c[3] = {center.x, center.y, center.z};
    const float h[3] = {std::fabs(half.x), std::fabs(half.y), std::fabs(half.z)};
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(dir[i]) < 1e-8f) {
            if (s[i] < c[i] - h[i] || s[i] > c[i] + h[i]) return false;
            continue;
        }
        float t1 = (c[i] - h[i] - s[i]) / dir[i];
        float t2 = (c[i] + h[i] - s[i]) / dir[i];
        float sg = -1.f;
        if (t1 > t2) {
            std::swap(t1, t2);
            sg = 1.f;
        }
        if (t1 > tmin) {
            tmin = t1;
            axis = i;
            sign = sg;
        }
        if (t2 < tmax) tmax = t2;
        if (tmin > tmax) return false;
    }
    if (tmin > 1.f || tmax < 0.f) return false;
    if (t) *t = tmin;
    if (normal) {
        Vec3 n{0.f, 0.f, 0.f};
        if (axis == 0) n.x = sign;
        else if (axis == 1) n.y = sign;
        else if (axis == 2) n.z = sign;
        else if (tmin <= 0.f) n = Vec3{0.f, 0.f, 0.f};
        *normal = n;
    }
    return true;
}

struct ActorHit {
    CollisionHit hit;
};

ActorShape cached_volume_shape(World& w, Object* volume) {
    auto [it, fresh] = g_volume_shapes.try_emplace(volume);
    auto& cached = it->second;
    if (!fresh && !cached.pivot_changed(volume)) return cached.shape;
    if (!fresh) ++g_volume_shape_generation;
    cached = {w.generation(), actor_shape(w, volume)};
    auto* pivot = own_prop(volume, PrePivot);
    if (pivot && pivot->pk == PropKind::Struct && pivot->size() >= sizeof(Vec3) && volume->props) {
        cached.pivot_offset = pivot->offset;
        std::memcpy(&cached.pivot, volume->props + pivot->offset, sizeof(Vec3));
    }
    return cached.shape;
}

bool shape_sweep(const ActorShape& shape, const Vec3& start, const Vec3& end,
                 const Vec3& extent, CollisionHit* out) {
    if (!shape.valid()) return false;
    const Vec3 half = vadd(shape.half_extent, extent);
    float t = 0.f;
    Vec3 n{0.f, 0.f, 0.f};
    if (!segment_box(start, end, shape.location, half, &t, &n)) return false;
    if (out) {
        out->hit = true;
        out->time = t;
        out->location = vadd(start, vmul(vsub(end, start), t));
        out->normal = n;
        out->actor = shape.component ? nullptr : nullptr;  // filled by the caller
        out->component = shape.component;
        out->source = CollisionSource::Synthetic;
    }
    return true;
}

bool line_hits_primitive(const ActorShape& shape, const Vec3& start, const Vec3& end) {
    if (shape.kind != ActorShape::Kind::Cylinder) {
        CollisionHit hit;
        return shape_sweep(shape, start, end, {}, &hit) && hit.time < 1.f;
    }
    const Vec3 s = vsub(start, shape.location), d = vsub(end, start);
    float enter = 0.f, leave = 1.f;
    const float h = shape.half_extent.z;
    if (d.z == 0.f) {
        if (std::fabs(s.z) > h) return false;
    } else {
        const float a = (-h - s.z) / d.z, b = (h - s.z) / d.z;
        enter = std::max(enter, std::min(a, b));
        leave = std::min(leave, std::max(a, b));
    }
    const float r = shape.half_extent.x;
    const float a = d.x * d.x + d.y * d.y, b = s.x * d.x + s.y * d.y;
    const float c = s.x * s.x + s.y * s.y - r * r;
    if (a == 0.f) {
        if (c > 0.f) return false;
    } else {
        const float disc = b * b - a * c;
        if (disc < 0.f) return false;
        const float root = detmath::sqrt(disc);
        enter = std::max(enter, (-b - root) / a);
        leave = std::min(leave, (-b + root) / a);
    }
    return enter <= leave && enter < 1.f;
}

bool is_owned_by(Object* actor, const Object* owner) {
    for (unsigned depth = 0; actor && depth < 1024; ++depth) {
        if (actor == owner) return true;
        actor = object_prop(actor, Owner);
    }
    return false;
}

bool is_based_on(Object* actor, const Object* base) {
    for (unsigned depth = 0; actor && depth < 1024; ++depth) {
        if (actor == base) return true;
        actor = object_prop(actor, Base);
    }
    return false;
}

bool trace_flag(Object* object, FieldId field) {
    // Synthetic or unmapped primitives can lack the engine flag entirely.
    return !own_prop(object, field) || bool_prop(object, field);
}

uint8_t actor_physics(Object* actor) {
    Property* p = own_prop(actor, Physics);
    return p && p->pk == PropKind::Byte && actor->props ? actor->props[p->offset] : 0;
}

constexpr uint8_t kPhysInterpolating = 7;
constexpr uint8_t kPhysRigidBody = 10;

bool is_encroacher(Object* actor) {
    const uint8_t physics = actor_physics(actor);
    return bool_prop(actor, CollideActors) &&
           (physics == kPhysRigidBody || physics == kPhysInterpolating ||
            bool_prop(actor, CollideAsEncroacher));
}

// IgnoreBlockingBy: AActor (PC 0x00b91e70), APawn (0x00b91ea0), AProjectile (0x00b91ee0), APlayerController (0x00ba46e0).
// The volumes answer without the rule of the plain actor: ABlockingVolume (0x00b8e730), ATdAIBlockingVolume (0x0122d290),
// ATdAIPawnBlockingVolume (0x0122cd00).
bool ignores_blocking(Object* actor, Object* other) {
    if (class_contains(actor, TdAIBlocking)) return true;
    if (class_contains(actor, TdAIPawnBlocking)) return false;
    if (class_contains(actor, BlockingVolume)) return class_contains(other, Projectile);
    return (bool_prop(actor, IgnoreEncroachers) && is_encroacher(other)) ||
           (class_contains(actor, Pawn) && actor_physics(actor) == kPhysRigidBody &&
            bool_prop(other, IgnoreRigidBodyPawns)) ||
           (class_contains(actor, PlayerController) &&
            actor_physics(other) == kPhysRigidBody && !class_contains(other, Vehicle)) ||
           (class_contains(actor, Projectile) && !bool_prop(actor, BlockedByInstigator) &&
            object_prop(actor, Instigator) == other) ||
           (class_contains(actor, KActorFromStatic) && class_contains(other, Pawn));
}

bool pawn_block_override(Object* pawn, Object* other) {
    if (!pawn) return false;
    const bool alice_flag = bool_prop(pawn, SkipAliceBlock);
    const bool npc_flag = bool_prop(pawn, SkipNPCBlock);
    if (!alice_flag && !npc_flag) return false;
    Object* candidate = class_contains(other, Pawn) ? other :
        class_contains(other, Controller) ? object_prop(other, ControllerPawn) : nullptr;
    if (!candidate || !class_contains(candidate, Pawn)) return false;
    const bool alice = class_contains(candidate, AlicePawn) || class_contains(other, PlayerController);
    return alice ? alice_flag : npc_flag;
}

bool blocks_source(Object* source, Object* actor, Object* component) {
    if (!source || !trace_flag(component, ComponentBlocksActors)) return false;
    if (bool_prop(actor, WorldGeometry))
        return bool_prop(source, CollideWorld) && bool_prop(actor, BlockActors);
    if (pawn_block_override(source, actor) || pawn_block_override(actor, source)) return false;
    if (ignores_blocking(actor, source) || ignores_blocking(source, actor)) return false;
    if (class_contains(actor, BrushActor) || is_encroacher(actor))
        return bool_prop(source, CollideWorld) && bool_prop(actor, BlockActors);
    if (class_contains(source, BrushActor) || is_encroacher(source))
        return bool_prop(actor, CollideWorld) && bool_prop(source, BlockActors);
    return bool_prop(actor, BlockActors) && bool_prop(source, BlockActors);
}

bool projectile_target(Object* actor, const CollisionClass& cls, Object* component) {
    return cls.types[Pawn] || bool_prop(actor, cls.fields[ProjTarget]) ||
           (bool_prop(actor, cls.fields[BlockActors]) && trace_flag(component, ComponentBlocksActors));
}

// APawn::ShouldTrace (PC 0x00f2e070): the Others flag reaches only a stationary pawn.
bool traced_as_other(Object* pawn, const CollisionClass& cls, uint32_t flags) {
    return (flags & kTraceOthers) != 0 && bool_prop(pawn, cls.fields[Stationary]);
}

// AActor::ShouldTrace (PC 0x00b92180), AInterpActor (0x00b92200), AKActor (0x00ea0cb0),
// AKAsset (0x00bd5030), AVolume (0x00b92260), APhysicsVolume (0x00b92340). Only the plain
// actor reads the flag of the component.
bool unseen_by_ai(Object* actor, const CollisionClass& cls, Object* component, uint32_t flags) {
    if (!(flags & kTraceAiSight)) return false;
    return bool_prop(actor, cls.fields[IgnoreForAITraces]) ||
           (!is_mover(cls) && !is_volume(actor) && bool_prop(component, TransparentToAI));
}

bool trace_actor_candidate(World& w, Object* other, Object* source, bool only_blocking,
                           const ActorLineTrace* script) {
    if (!other || other == source || !other->props || !other->cls || !w.is_live(other)) return false;
    const auto& cls = collision_class(other->cls);
    if (!bool_prop(other, cls.fields[CollideActors])) return false;
    if (only_blocking && !bool_prop(other, cls.fields[BlockActors])) return false;
    if (!script) return !in_world_geometry(other, cls);
    if (cls.types[BlockingVolume]) return false;
    if (script->skip_pawns && cls.types[Pawn] && !traced_as_other(other, cls, script->flags)) return false;
    // Reject non-targets before building their shapes. Physics volumes and
    // world geometry can pass accepts() independently of the target flags.
    // A null component leaves BlockActors permissive until the exact check.
    if (!script->physics_volumes && !cls.types[DynamicBlockingVolume] &&
        !bool_prop(other, cls.fields[WorldGeometry])) {
        if (script->targets == ActorTraceTargets::World && !is_mover(cls)) return false;
        if (script->targets == ActorTraceTargets::Projectile &&
            !projectile_target(other, cls, nullptr)) return false;
    }
    const auto* component = object_prop(other, cls.fields[CollisionComponent]);
    const auto* comp_class = component && component->cls ? &collision_class(component->cls) : nullptr;
    if (comp_class && comp_class->types[StaticMesh]) return false;
    if (!comp_class || !comp_class->types[BrushComp]) return true;
    // Only BlockingVolume brushes are cooked into the level collision world
    // (dropped just above). UE3 keeps every other brush in the collision
    // octree whatever its actor class, Volume or not, so triggers with brush
    // bounds participate too.
    return !cls.types[StreamingVolume];
}

bool script_shape_enabled(Object* actor, Object* component, const Vec3& extent,
                          const ActorLineTrace* script) {
    if (!script) return true;
    const bool ray = extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
    return trace_flag(component, ComponentCollides) &&
           trace_flag(component, ray ? BlockZeroExtent : BlockNonZeroExtent) &&
           script->accepts(actor, component, CollisionSource::None);
}

}  // namespace

static Object* secondary_cylinder(World& w, Object* actor, bool flags);

void actor_collision_note_write() { ++g_motion_write_epoch; }
void actor_collision_note_store(bool lent) {
    ++g_collision_stores;
    g_collision_lent |= lent;
}
uint64_t actor_collision_stores() { return g_collision_stores; }

uint32_t retail_script_trace_flags(bool actors, bool hit_info, int32_t extra, bool ignores_destruction) {
    uint32_t flags = actors ? (extra & 8 ? 0x20DFu : 0x20BFu) : 0x2086u;
    if (hit_info) flags |= 0x800;
    if (extra & 1) flags |= 0x20000;
    if (extra & 2) flags |= 0x8000;
    if (extra & 4) flags &= ~0x2u;
    if (ignores_destruction) flags |= 0x100000;
    return flags;
}

void adjust_retail_trace_hit(CollisionHit& hit, Vec3 start, Vec3 end) {
    const bool simple = hit.source == CollisionSource::Convex ||
                        hit.source == CollisionSource::Box || hit.source == CollisionSource::Sphere;
    if (!simple && hit.source != CollisionSource::StaticMesh) return;
    const Vec3 delta{end.x - start.x, end.y - start.y, end.z - start.z};
    const float distance = detmath::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
    if (distance <= 0.f) return;
    hit.time = retail_trace_time(hit.time, distance, false, !simple);
    hit.location = {start.x + delta.x * hit.time, start.y + delta.y * hit.time, start.z + delta.z * hit.time};
}

Object* script_trace_source(Object* caller, bool force_controller) {
    if (!force_controller && class_contains(caller, Controller)) {
        if (Object* pawn = object_prop(caller, ControllerPawn)) return pawn;
    }
    return caller;
}

static bool skips_desired_blocking(const Object* pawn, const CollisionClass* cls) {
    return pawn && (pawn->skip_desired_npc_blocking ||
                    (cls && cls->types[Pawn] && bool_prop(pawn, cls->fields[SkipDesiredVolumeBlock])));
}

bool skips_desired_blocking_volume(const Object* pawn, const Object* volume) {
    if (!volume || !volume->cls) return false;
    const auto& cls = collision_class(volume->cls);
    return cls.types[BlockingVolume] && bool_prop(volume, cls.fields[BlockingDesiredNPC]) &&
           skips_desired_blocking(pawn, pawn && pawn->cls ? &collision_class(pawn->cls) : nullptr);
}

bool should_alice_collide(World& world, Object* controller, Object* actor, Object* component) {
    bool collides = false;
    world.event_parms(controller, "shouldAliceCollide", [&](Function* fn, uint8_t* parms) {
        fill_object(fn, parms, "touchedActor", actor);
        fill_object(fn, parms, "HitComponent", component);
    }, [&](Function* fn, const uint8_t* parms) {
        if (fn->return_prop) collides = bool_get(fn->return_prop, parms + fn->return_prop->offset);
    });
    return collides;
}

static bool brush_hull_overlap(const Object* volume, const ActorShape& shape, bool fallback,
                               const Vec3* ray = nullptr, float* time = nullptr, Vec3* normal = nullptr);

// AI brushes share the level BVH with other world geometry. Do this before
// the generic world-geometry branch, both for MoveActor and for script traces.
static bool td_volume_allows_trace(const CollisionClass& cls, const Object* volume,
                                   const Object* source, uint32_t flags) {
    if (cls.types[TdAIPawnBlocking]) { // 0x0122d1b0, 0x01233460
        if (class_contains(source, TdScout)) return true;
        return class_contains(source, TdBot) &&
               live_field(source, Health).as<int32_t>(PropKind::Int) > 0 &&
               !live_field(source, IgnoreAIBlocking).flag() &&
               live_field(source, MovementState).as<uint8_t>(PropKind::Byte) != 77; // StumbleFalling
    }
    if (cls.types[TdAIKeepMoving]) return !source || class_contains(source, TdBot); // 0x0122d130
    if (cls.types[TdAIBlocking]) { // 0x0122ccb0 only blocks a trace from outside
        if (!source || !(flags & 0x100000u)) return false;
        ActorShape point;
        point.kind = ActorShape::Kind::Box;
        point.location = live_field(source, Location).as<Vec3>(PropKind::Struct);
        auto cached = g_volume_shapes.find(volume);
        const bool inside_bounds = cached != g_volume_shapes.end() && cached->second.shape.valid() &&
                                   shapes_overlap(point, cached->second.shape);
        return !brush_hull_overlap(volume, point, inside_bounds);
    }
    return !cls.types[TdCoverGroup] && !cls.types[TdPathLimits]; // 0x0122df30, 0x0122ed10
}

bool ActorLineTrace::accepts(Object* actor, Object* component, CollisionSource geometry) const {
    if (targets == ActorTraceTargets::Pawns && !class_contains(actor, Pawn)) return false;
    // BSP is queried outside the octree and has no actor ownership filter.
    if (geometry == CollisionSource::Bsp) return true;
    if (source && (is_owned_by(actor, source) || is_owned_by(source, actor))) return false;
    if (geometry == CollisionSource::Terrain || geometry == CollisionSource::Synthetic) return true;
    // UE3's octree skips a primitive whose owner is null before it consults
    // ShouldTrace (UnOctree.cpp:944, :1337, :1554).
    if (!actor) return false;
    static const CollisionClass unbound;
    const auto& cls = actor->cls ? collision_class(actor->cls) : unbound;
    if (skip_pawns && cls.types[Pawn] && !traced_as_other(actor, cls, flags)) return false;
    if (!td_volume_allows_trace(cls, actor, source, flags)) return false;
    if (cls.types[BlockingVolume] && bool_prop(actor, cls.fields[BlockingDesiredNPC]) &&
        skips_desired_blocking(source, source && source->cls ? &collision_class(source->cls) : nullptr))
        return false;
    if ((cls.types[TriggerPawnsOnly] || (is_volume(actor) && bool_prop(actor, cls.fields[PawnsOnly]))) &&
        !class_contains(source, Pawn)) return false;
    const bool mover = is_mover(cls);
    const bool unseen = unseen_by_ai(actor, cls, component, flags);
    if (unseen && (mover || bool_prop(actor, cls.fields[WorldGeometry]))) return false;
    if (!unseen && physics_volumes && has_class(actor, g_physics_volume_class)) return true;
    if (mover && skip_movers) return false;
    if (!mover && !unseen &&
        (bool_prop(actor, cls.fields[WorldGeometry]) || cls.types[DynamicBlockingVolume])) return true;
    if (!mover && targets == ActorTraceTargets::World) return false;
    if (pawn_block_override(source, actor)) return false;
    if (targets == ActorTraceTargets::Blocking) return blocks_source(source, actor, component);
    return targets != ActorTraceTargets::Projectile || projectile_target(actor, cls, component);
}

LineTraceQuery ActorLineTrace::geometry_query(std::vector<CollisionHit>* hits) const {
    return {[](const void* context, Object* actor, Object* component, CollisionSource source) {
                return static_cast<const ActorLineTrace*>(context)->accepts(actor, component, source);
            },
            this, hits, complex};
}

// Index the XY projection. Z and all eligibility rules are still checked by
// the original narrow phase. Bounds with unusual coordinates or a large cell
// footprint go through an always-tested list.
namespace {

struct CellRect {
    int x0 = 0, x1 = -1, y0 = 0, y1 = -1;
    bool empty() const { return x0 > x1; }
    bool operator==(const CellRect& r) const {
        return x0 == r.x0 && x1 == r.x1 && y0 == r.y0 && y1 == r.y1;
    }
};

CellRect shape_cells(const ActorShape& shape) {
    constexpr double cell_size = 512.0;
    constexpr double coordinate_limit = 268435456.0;
    const auto axis = [&](float center, float extent, int& first, int& last) {
        if (!std::isfinite(center) || !std::isfinite(extent) || extent < 0.f) return false;
        // The narrow phase rounds both the center difference and extent sum
        // to float. Round the projected bounds out far enough to include
        // contacts accepted at that precision, even on a cell boundary.
        const double magnitude = std::fabs(double(center)) + extent;
        const double pad = 4.0 * std::numeric_limits<float>::epsilon() * (magnitude + 1.0);
        if (magnitude + pad >= coordinate_limit) return false;
        first = int(std::floor((double(center) - extent - pad) / cell_size));
        last = int(std::floor((double(center) + extent + pad) / cell_size));
        return true;
    };
    CellRect cells;
    if (!axis(shape.location.x, shape.half_extent.x, cells.x0, cells.x1) ||
        !axis(shape.location.y, shape.half_extent.y, cells.y0, cells.y1) ||
        int64_t(cells.x1 - cells.x0 + 1) * (cells.y1 - cells.y0 + 1) > 64)
        return {};
    return cells;
}

constexpr uint32_t kNil = UINT32_MAX;

// Multiplicative hashes with power-of-two tables: no integer division, which
// the Cortex-A9 runs in software.
inline uint32_t mix_cell(uint64_t key) {
    uint32_t h = uint32_t(key >> 32) * 0x9e3779b1u ^ uint32_t(key) * 0x85ebca6bu;
    return h ^ (h >> 15);
}
inline uint32_t mix_pointer(const void* p) {
    const uint64_t v = uint64_t(reinterpret_cast<uintptr_t>(p));
    uint32_t h = uint32_t(v >> 3) * 0x9e3779b1u ^ uint32_t(v >> 35) * 0x85ebca6bu;
    return h ^ (h >> 16);
}

// Entry ids per 512-unit cell. Cell lists are singly linked through a shared
// node pool, so moving an actor reuses freed nodes and a new cell needs only a
// table slot. A cell that becomes empty keeps its slot; the table is cleared
// only when the whole index is rebuilt.
class TouchGrid {
public:
    void clear() {
        for (Cell& c : table_) c = Cell{};
        used_ = 0;
        nodes_.clear();
        free_ = kNil;
    }

    void insert(uint32_t entry, const CellRect& r) {
        for_cells(r, [&](uint64_t key) {
            Cell& cell = table_[find_or_add(key)];
            uint32_t node = free_;
            if (node != kNil) {
                free_ = nodes_[node].next;
            } else {
                node = uint32_t(nodes_.size());
                nodes_.push_back(Node{});
            }
            nodes_[node] = Node{entry, cell.head};
            cell.head = node;
        });
    }

    void remove(uint32_t entry, const CellRect& r) {
        for_cells(r, [&](uint64_t key) {
            const uint32_t at = find(key);
            if (at == kNil) return;
            uint32_t* link = &table_[at].head;
            while (*link != kNil && nodes_[*link].entry != entry) link = &nodes_[*link].next;
            if (*link == kNil) return;
            const uint32_t node = *link;
            *link = nodes_[node].next;
            nodes_[node].next = free_;
            free_ = node;
        });
    }

    template<class F>
    void gather(const CellRect& r, F visit) const {
        if (table_.empty()) return;
        for_cells(r, [&](uint64_t key) {
            const uint32_t at = find(key);
            if (at == kNil) return;
            for (uint32_t node = table_[at].head; node != kNil; node = nodes_[node].next)
                visit(nodes_[node].entry);
        });
    }

private:
    struct Cell {
        uint64_t key = 0;
        uint32_t head = kNil;
        bool used = false;
    };
    struct Node {
        uint32_t entry = kNil;
        uint32_t next = kNil;
    };

    template<class F>
    static void for_cells(const CellRect& rect, F visit) {
        for (int x = rect.x0; x <= rect.x1; ++x)
            for (int y = rect.y0; y <= rect.y1; ++y)
                visit((uint64_t(uint32_t(x)) << 32) | uint32_t(y));
    }

    uint32_t find(uint64_t key) const {
        const uint32_t mask = uint32_t(table_.size() - 1);
        for (uint32_t i = mix_cell(key) & mask;; i = (i + 1) & mask) {
            const Cell& c = table_[i];
            if (!c.used) return kNil;
            if (c.key == key) return i;
        }
    }

    uint32_t find_or_add(uint64_t key) {
        if (table_.empty() || (used_ + 1) * 2 > table_.size()) grow();
        const uint32_t mask = uint32_t(table_.size() - 1);
        for (uint32_t i = mix_cell(key) & mask;; i = (i + 1) & mask) {
            Cell& c = table_[i];
            if (c.used && c.key == key) return i;
            if (!c.used) {
                c = Cell{key, kNil, true};
                ++used_;
                return i;
            }
        }
    }

    void grow() {
        std::vector<Cell> old(table_.empty() ? 256 : table_.size() * 2);
        old.swap(table_);
        const uint32_t mask = uint32_t(table_.size() - 1);
        for (const Cell& c : old) {
            if (!c.used) continue;
            uint32_t i = mix_cell(c.key) & mask;
            while (table_[i].used) i = (i + 1) & mask;
            table_[i] = c;
        }
    }

    std::vector<Cell> table_;
    size_t used_ = 0;
    std::vector<Node> nodes_;
    uint32_t free_ = kNil;
};

// Object pointer to entry id, open addressed with backward-shift deletion.
class EntryMap {
public:
    void clear() {
        for (Slot& s : table_) s = Slot{};
        count_ = 0;
    }

    // False when the object is already present.
    bool insert(const Object* key, uint32_t value) {
        if (table_.empty() || (count_ + 1) * 2 > table_.size()) grow();
        const uint32_t mask = uint32_t(table_.size() - 1);
        for (uint32_t i = mix_pointer(key) & mask;; i = (i + 1) & mask) {
            if (table_[i].key == key) return false;
            if (!table_[i].key) {
                table_[i] = Slot{key, value};
                ++count_;
                return true;
            }
        }
    }

    uint32_t find(const Object* key) const {
        if (table_.empty() || !key) return kNil;
        const uint32_t mask = uint32_t(table_.size() - 1);
        for (uint32_t i = mix_pointer(key) & mask;; i = (i + 1) & mask) {
            if (table_[i].key == key) return table_[i].value;
            if (!table_[i].key) return kNil;
        }
    }

    void erase(const Object* key, uint32_t value) {
        if (table_.empty() || !key) return;
        const uint32_t mask = uint32_t(table_.size() - 1);
        uint32_t i = mix_pointer(key) & mask;
        while (table_[i].key && !(table_[i].key == key && table_[i].value == value))
            i = (i + 1) & mask;
        if (!table_[i].key) return;
        // Shift later members of the probe run back into the hole.
        for (uint32_t j = (i + 1) & mask; table_[j].key; j = (j + 1) & mask) {
            const uint32_t home = mix_pointer(table_[j].key) & mask;
            if (((j - home) & mask) >= ((j - i) & mask)) {
                table_[i] = table_[j];
                i = j;
            }
        }
        table_[i] = Slot{};
        --count_;
    }

private:
    struct Slot {
        const Object* key = nullptr;
        uint32_t value = kNil;
    };

    void grow() {
        std::vector<Slot> old(table_.empty() ? 1024 : table_.size() * 2);
        old.swap(table_);
        const uint32_t mask = uint32_t(table_.size() - 1);
        for (const Slot& s : old) {
            if (!s.key) continue;
            uint32_t i = mix_pointer(s.key) & mask;
            while (table_[i].key) i = (i + 1) & mask;
            table_[i] = s;
        }
    }

    std::vector<Slot> table_;
    size_t count_ = 0;
};

Object* collision_component(Object* actor, const CollisionClass& cls) {
    if (Object* comp = object_prop(actor, cls.fields[CollisionComponent])) return comp;
    if (Object* comp = object_prop(actor, cls.fields[CollisionCylinder])) return comp;
    return object_prop(actor, cls.fields[CylinderComponent]);
}

Object* collision_component(Object* actor) {
    return actor && actor->cls ? collision_component(actor, collision_class(actor->cls)) : nullptr;
}

// PC SetCollision (0xB9F6A0) ends existing pairs when collision is disabled.
// Its destination query (0xB9AAA0) rejects blockers and checks the extent
// flag on the hit component. PhysicsVolume.Touch and TimerPop test pain
// themselves, so a painless PhysicsVolume must keep its Touching list.
// bPhysicsOnContact affects zone selection only.
bool volume_contact(Object* pawn, Object* vol, bool point = false) {
    if (!vol || !vol->cls) return false;
    const auto& cls = collision_class(vol->cls);
    if (cls.types[StreamingVolume] || !bool_prop(vol, cls.fields[CollideActors]) ||
        !bool_prop(pawn, CollideActors)) return false;
    if (!cls.volume_touch && !has_class(vol, g_physics_volume_class) &&
        !has_class(vol, g_trigger_volume_class) && !has_class(vol, g_checkpoint_volume_class) &&
        !bool_prop(vol, cls.fields[PainCausing])) return false;
    Object* component = collision_component(vol, cls);
    return trace_flag(component, ComponentCollides) &&
           trace_flag(component, point ? BlockZeroExtent : BlockNonZeroExtent) &&
           !blocks_source(pawn, vol, component);
}

bool eligible_touch(World& w, Object* pawn, Object* other) {
    return other && other != pawn && other->props && other->cls && w.is_live(other) &&
           !is_volume(other) && !is_level_streaming_volume(other) &&
           bool_prop(other, CollideActors) && !in_world_geometry(other);
}

bool eligible_volume(World& w, Object* pawn, Object* other) {
    return other && other != pawn && other->props && other->cls && w.is_live(other) &&
           is_volume(other) && !is_level_streaming_volume(other);
}

// Reusable vectors for the pass. A callback can start a nested pass, so each
// nesting depth owns its own buffer; after warm-up no pass allocates.
template<class T>
class Scratch {
public:
    Scratch() : depth_(level()++) {
        auto& p = pool();
        if (p.size() <= depth_) p.resize(depth_ + 1);
        p[depth_].clear();
    }
    ~Scratch() { --level(); }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
    std::vector<T>& get() { return pool()[depth_]; }

private:
    // A deque keeps every buffer in place while a deeper pass adds one.
    static std::deque<std::vector<T>>& pool() {
        static std::deque<std::vector<T>> buffers;
        return buffers;
    }
    static size_t& level() {
        static size_t depth = 0;
        return depth;
    }
    size_t depth_;
};

}  // namespace

// The broad phase reads no write hooks. Each indexed actor keeps the addresses
// and values of every word its eligibility and bounds were computed from. A
// touch query first compares those words with their current values and re-bins
// only the actors whose words changed, so any writer (script, natives holding
// out pointers, Kismet, Matinee, C++) is seen at the next query. Volumes use
// the static shape cache the full scan uses and need no comparison.
// What a scan can tell about an actor before the full filters, on the live bytes.
// clear() is the first test of sweep_cylinder_component. The class of the component is compared, so a component replaced by a
// raw write is measured as itself or not at all.
struct CylinderPlace {
    const Class* cylinder = nullptr;
    uint16_t location = 0, component = 0, radius = 0, height = 0;
    uint16_t second = 0;  // where a TdPawn keeps his second cylinder, 0 without one
    bool pawn = false;
    bool no_script = false;  // a BlockingVolume, which the level holds
    // The flags that can make a projectile target of an actor who is not a pawn:
    // bWorldGeometry, bProjTarget and bBlockActors, in at most two words.
    bool flagged = false;
    uint16_t flag_at[2]{};
    uint32_t flag_mask[2]{};

    // Without any of them trace_actor_candidate drops him.
    bool no_target(const Object* actor) const {
        if (!flagged || !actor->props) return false;
        uint32_t a, b;
        std::memcpy(&a, actor->props + flag_at[0], 4);
        std::memcpy(&b, actor->props + flag_at[1], 4);
        return !((a & flag_mask[0]) | (b & flag_mask[1]));
    }

    bool operator==(const CylinderPlace& o) const {
        return cylinder == o.cylinder && location == o.location && component == o.component && radius == o.radius &&
               height == o.height && second == o.second && pawn == o.pawn && no_script == o.no_script && flagged == o.flagged &&
               std::equal(flag_at, flag_at + 2, o.flag_at) && std::equal(flag_mask, flag_mask + 2, o.flag_mask);
    }

    static CylinderPlace of(const CollisionClass& cls, const Object* component) {
        CylinderPlace out;
        out.no_script = cls.types[BlockingVolume];
        out.flagged = !cls.types[Pawn] && !cls.types[DynamicBlockingVolume];
        int words = 0;
        for (const FieldId id : {WorldGeometry, ProjTarget, BlockActors}) {
            const auto* p = cls.fields[id];
            if (!p || p->pk != PropKind::Bool) continue;
            int w = 0;
            while (w < words && out.flag_at[w] != p->offset) ++w;
            if (w == 2 || p->offset < 0 || p->offset > UINT16_MAX) { out.flagged = false; break; }
            if (w == words) {
                out.flag_at[w] = uint16_t(p->offset);
                if (++words == 1) out.flag_at[1] = out.flag_at[0];
            }
            out.flag_mask[w] |= p->bool_mask;
        }
        if (!words) out.flagged = false;
        if (!component || !component->cls) return out;
        const auto& comp = collision_class(component->cls);
        const auto* at = cls.fields[Location];
        const auto* slot = cls.fields[CollisionComponent];
        const auto* r = comp.fields[CollisionRadius];
        const auto* h = comp.fields[CollisionHeight];
        const auto fits = [](const Property* p) { return p && p->offset >= 0 && p->offset <= UINT16_MAX; };
        if (!comp.types[CylinderComp] || !fits(at) || !fits(slot) || !fits(r) || !fits(h) ||
            at->pk != PropKind::Struct || at->size() < 12 || r->pk != PropKind::Float || h->pk != PropKind::Float)
            return out;
        out.cylinder = component->cls;
        out.location = uint16_t(at->offset);
        out.component = uint16_t(slot->offset);
        out.radius = uint16_t(r->offset);
        out.height = uint16_t(h->offset);
        out.pawn = cls.types[Pawn];
        if (const auto* second = cls.fields[ActorCylinder]; cls.types[TdPawnClass] && second) {
            if (!fits(second)) return {};
            out.second = uint16_t(second->offset);
        }
        return out;
    }

    bool clear(const Object* actor, const Vec3& start, const Vec3& end, const Vec3& extent) const {
        if (!cylinder || !actor->props) return false;
        const Object* comp;
        std::memcpy(&comp, actor->props + component, sizeof comp);
        if (!comp || comp->cls != cylinder || !comp->props) return false;
        float r, h;
        std::memcpy(&r, comp->props + radius, 4);
        std::memcpy(&h, comp->props + height, 4);
        if (!(r > 0.01f && h > 0.01f)) return false;
        if (second) {
            const Object* wide;
            std::memcpy(&wide, actor->props + second, sizeof wide);
            if (wide) {
                if (wide->cls != cylinder || !wide->props) return false;
                float wide_r, wide_h;
                std::memcpy(&wide_r, wide->props + radius, 4);
                std::memcpy(&wide_h, wide->props + height, 4);
                r = std::max(r, wide_r);
                h = std::max(h, wide_h);
            }
        }
        // Most lines miss on X alone. Read only the axes reached, but
        // validate both components before ruling out a possible contact.
        const auto outside = [](float a, float b, const uint8_t* axis, float limit) {
            float center;
            std::memcpy(&center, axis, 4);
            return (a < center - limit && b < center - limit) || (a > center + limit && b > center + limit);
        };
        const auto* at = actor->props + location;
        return outside(start.x, end.x, at, r + extent.x) || outside(start.y, end.y, at + 4, r + extent.y) ||
               outside(start.z, end.z, at + 8, h + extent.z);
    }
};

#if ME_HOST_CHECKS
// Repeats in full what the place alone has rejected.
bool check_actor_scan() {
    static const bool on = std::getenv("ME_CHECK_ACTOR_SCAN") != nullptr;
    return on;
}
void audit_actor_scan(const Object* actor, bool same) {
    struct Audit {
        unsigned long long rejected = 0, differences = 0;
        ~Audit() {
            std::fprintf(stderr, "ME_CHECK_ACTOR_SCAN rejected=%llu differences=%llu\n", rejected, differences);
        }
    };
    static Audit audit;
    ++audit.rejected;
    if (same) return;
    ++audit.differences;
    throw std::logic_error("actor scan skipped a hit: " + actor->path());
}
#endif

#if ME_HOST_CHECKS
bool check_touch_gates() {
    static const bool on = std::getenv("ME_CHECK_TOUCH_GATES") != nullptr;
    return on;
}
struct TouchGateAudit {
    unsigned long long polls = 0, full = 0, gates = 0, lists = 0, listed = 0;
    ~TouchGateAudit() {
        if (polls)
            std::fprintf(stderr, "ME_CHECK_TOUCH_GATES polls=%llu full=%llu gates=%llu lists=%llu actors=%llu differences=0\n",
                         polls, full, gates, lists, listed);
    }
} g_touch_gate_audit;
#endif

#if ME_HOST_CHECKS
struct LevelIndexAudit {
    unsigned long long checks = 0, classes = 0, actors = 0, waiting = 0, queries = 0, more = 0;
    ~LevelIndexAudit() {
        if (checks && std::getenv("ME_CHECK_LEVEL_INDEX"))  // a test can turn the check on as well
            std::fprintf(stderr, "ME_CHECK_LEVEL_INDEX checks=%llu classes=%llu actors=%llu waiting=%llu queries=%llu more=%llu differences=0\n",
                         checks, classes, actors, waiting, queries, more);
    }
} g_level_index_audit;

// A class that stayed must bind today as it did when it was first seen.
void check_collision_classes() {
    for (const auto& [cls, kept] : g_collision_classes) {
        const CollisionClass now = make_collision_class(cls);
        ++g_level_index_audit.classes;
        if (!std::equal(std::begin(now.fields), std::end(now.fields), kept.fields) ||
            !std::equal(std::begin(now.types), std::end(now.types), kept.types) ||
            now.volume_touch != kept.volume_touch)
            throw std::logic_error("stale collision class: " + cls->path());
    }
}
#endif

#if ME_HOST_CHECKS
// ME_CHECK_PARTICLE_SCAN: walk all actors as well for each list of projectile targets.
bool check_particle_scan() {
    static const bool on = std::getenv("ME_CHECK_PARTICLE_SCAN") != nullptr;
    return on;
}
#endif

class TouchBroadphase {
public:
    explicit TouchBroadphase(TouchBroadphaseMode mode) : mode(mode) { ++alive_; }
    ~TouchBroadphase() { --alive_; }
    TouchBroadphase(const TouchBroadphase&) = delete;
    TouchBroadphase& operator=(const TouchBroadphase&) = delete;

    // The shapes dropped since `before` belong to entries that leave() has released.
    static void shapes_left(World& w, uint64_t before) {
        auto* index = w.touch_broadphase_.get();
        if (index && index->revision_ == kLeft && index->volume_generation_ == before)
            index->volume_generation_ = g_volume_shape_generation;
    }

    // These objects are about to be freed, and what comes next can get their
    // addresses. Release the actors among them, and each actor that stays but
    // was measured by one of them: his watch reads the memory of that component.
    // The next query puts him back. Nothing asks between this call and the end
    // of the departure. `again` repeats a call for the same objects.
    static void leave(World& w, const ObjectSet& removed, bool again) {
        auto* index = w.touch_broadphase_.get();
        if (departure_index_slow || !index || alive_ > 1) {
            if (!again || !departure_index_slow) ++g_touch_epoch;
            return;
        }
        // Destroyed actors are freed without a new object_generation().
        index->motion_revision_ = ~uint64_t(0);
        if (!index->current()) return;  // the next query builds it from nothing
        if (!again || index->revision_ != kLeft) index->release_all(removed);
        index->linker_generation_ = object_generation();
        index->left_generation_ = object_generation() + 1;
    }

    // Each store into a field that decides who can be touched is counted.
    static bool counts_stores(World& w) {
        return !touch_gates_slow && w.linker().profile() == GameProfile::MirrorsEdge;
    }
    // The count that an answer read now belongs to. While a function may hold
    // a lent field the answer is not kept: it stores without another report.
    static uint64_t settled_stores(World& w) {
        if (g_collision_lent && w.vm().at_unload_safe_point()) g_collision_lent = false;
        return g_collision_lent ? UINT64_MAX : g_collision_stores;
    }

    // Blocking script traces reject BlockingVolumes (handled by the level)
    // and require bBlockActors. Unlike the motion-list gates this latter
    // flag may change without an epoch bump, so sample its packed word on
    // every trace. The surviving actors still run the complete live filter.
    struct BlockGate {
        Object* actor;
        int32_t offset;
        uint32_t mask;
        CylinderPlace place;

        bool enabled() const { return actor->props && (load(actor->props + offset) & mask) != 0; }
        bool operator==(const BlockGate& o) const {
            return actor == o.actor && offset == o.offset && mask == o.mask && place == o.place;
        }
    };
    static const std::vector<BlockGate>* blockers(World& w, bool sweep) {
        auto* index = w.touch_broadphase_.get();
        if (!index || w.linker().profile() != GameProfile::MirrorsEdge) return nullptr;
        index->motion_candidates(w, sweep);
        return sweep ? &index->sweep_gates_ : &index->block_gates_;
    }
    // One place for each entry of motion_candidates(w, false), in its order.
    static const std::vector<CylinderPlace>* places(World& w) {
        auto* index = w.touch_broadphase_.get();
        if (!index || w.linker().profile() != GameProfile::MirrorsEdge) return nullptr;
        index->motion_candidates(w, false);
        return &index->places_;
    }

    // The actors that a projectile can have as a target, in the order of motion_candidates(w, false). An actor who has lost
    // the flags may still be listed, so ask no_target(). Null: walk places().
    struct Aim {
        Object* actor;
        CylinderPlace place;
    };
    static const std::vector<Aim>* aims(World& w) {
        auto* index = w.touch_broadphase_.get();
        if (!index || particle_scan_slow || trace_lists_slow || !counts_stores(w)) return nullptr;
        // The function that holds a lent flag stores without another report.
        if (index->aim_lent_) {
            if (!w.vm().at_unload_safe_point()) return nullptr;
            index->aim_lent_ = false;
            index->motion_revision_ = ~uint64_t(0);
        }
        index->motion_candidates(w, false);
        for (const Object* actor : index->aim_stores_) index->admit_aim(actor);
        index->aim_stores_.clear();
#if ME_HOST_CHECKS
        if (check_particle_scan() || check_touch_gates()) index->check_aims();
#endif
        return &index->aims_;
    }
    static void aim_stored(World& w, const Object* actor, bool lent) {
        auto* index = w.touch_broadphase_.get();
        if (!index) return;  // the first list reads the flags
        index->aim_lent_ |= lent;
        auto& stores = index->aim_stores_;
        if (std::find(stores.begin(), stores.end(), actor) != stores.end()) return;
        if (stores.size() < 64) return stores.push_back(actor);
        stores.clear();
        index->motion_revision_ = ~uint64_t(0);  // nobody asked for long: read all flags again
    }
    // Puts an actor who is in the lists among the targets, at his place.
    void admit_aim(const Object* actor) {
        size_t in_motion = 0, before = 0, i = 0;
        for (; i < listed_.size() && listed_[i] != actor; ++i) {
            in_motion += lists_of_[i] & InMotion;
            before += (lists_of_[i] & InAims) != 0;
        }
        if (i == listed_.size() || !(lists_of_[i] & InMotion) || (lists_of_[i] & InAims) || !aimed(listed_[i], places_[in_motion])) return;
        lists_of_[i] |= InAims;
        aims_.insert(aims_.begin() + std::ptrdiff_t(before), {listed_[i], places_[in_motion]});
    }
    static bool aimed(const Object* actor, const CylinderPlace& place) {
        return actor && !place.no_script && !place.no_target(actor);
    }
#if ME_HOST_CHECKS
    // Each target of now is listed, in the order of the actors.
    void check_aims() const {
        static struct Audit {
            unsigned long long lists = 0, actors = 0, listed = 0;
            ~Audit() {
                if (lists) std::fprintf(stderr, "ME_CHECK_PARTICLE_SCAN lists=%llu actors=%llu listed=%llu differences=0\n", lists, actors, listed);
            }
        } audit;
        ++audit.lists;
        audit.actors += motion_.size();
        audit.listed += aims_.size();
        size_t next = 0;
        for (size_t i = 0; i < motion_.size(); ++i) {
            if (next < aims_.size() && aims_[next].actor == motion_[i] && aims_[next].place == places_[i]) ++next;
            else if (aimed(motion_[i], places_[i])) throw std::logic_error("a projectile target is not listed: " + motion_[i]->path());
        }
        if (next != aims_.size()) throw std::logic_error("the projectile targets are out of order");
    }
#endif

    const std::vector<Object*>& motion_candidates(World& w, bool pawn_sweep) {
        // Script traces still see volumes and brushes. Actor movement rejects
        // both, so keep its smaller list in the same actor order. The remaining
        // per-query filters (including bBlockActors) read live data.
        const bool counted = counts_stores(w);
        if (motion_revision_ == w.actor_list_revision() && motion_epoch_ == g_touch_epoch &&
            motion_write_epoch_ == (counted ? g_collision_stores : g_motion_write_epoch) &&
            motion_generation_ == object_generation()) {
#if ME_HOST_CHECKS
            if (counted && check_touch_gates()) check_motion(w);
#endif
            return pawn_sweep ? sweep_ : motion_;
        }
        // Nothing but the list of actors has moved, so each actor keeps the answer that he has.
        const bool keep = counted && !trace_lists_slow && recorded_ && motion_revision_ != ~uint64_t(0) &&
                          motion_epoch_ == g_touch_epoch && motion_write_epoch_ == g_collision_stores &&
                          motion_generation_ == object_generation();
        if (keep) {
            follow_actors(w);
        } else {
            motion_.clear();
            sweep_.clear();
            block_gates_.clear();
            sweep_gates_.clear();
            aims_.clear();
            places_.clear();
            listed_.clear();
            lists_of_.clear();
            recorded_ = counted && !trace_lists_slow;
            for (auto* actor : w.actors()) {
                const uint8_t in = list_actor(actor);
                if (recorded_) lists_of_.push_back(in);
            }
            if (recorded_) listed_ = w.actors();
        }
        motion_revision_ = w.actor_list_revision();
        motion_epoch_ = g_touch_epoch;
        motion_write_epoch_ = counted ? settled_stores(w) : g_motion_write_epoch;
        motion_generation_ = object_generation();
#if ME_HOST_CHECKS
        if (keep && (check_touch_gates() || check_level_index)) check_motion(w);
#endif
        return pawn_sweep ? sweep_ : motion_;
    }

    enum : uint8_t { InMotion = 1, InSweep = 2, InBlock = 4, InSweepGates = 8, InAims = 16 };

    // Puts one actor at the end of the lists that he belongs to.
    uint8_t list_actor(Object* actor) {
#if ME_HOST_CHECKS
        ++trace_list_visits;
#endif
        uint8_t in = InMotion;
        CylinderPlace place;
        if (actor && actor->cls && actor->props) {
            const auto& cls = collision_class(actor->cls);
            auto* flag = cls.fields[CollideActors];
            if (flag && flag->pk == PropKind::Bool && !bool_prop(actor, flag)) return 0;
            auto* p = cls.fields[CollisionComponent];
            auto* component = object_prop(actor, p);
            if (class_contains(component, StaticMesh)) return 0;
            const auto* block = cls.fields[BlockActors];
            const bool can_block = block && block->pk == PropKind::Bool;
            place = CylinderPlace::of(cls, component);
            if (!cls.types[BlockingVolume] && can_block) {
                block_gates_.push_back({actor, block->offset, block->bool_mask, place});
                in |= InBlock;
            }
            if (!bool_prop(actor, cls.fields[WorldGeometry]) && !class_contains(component, BrushComp) &&
                !is_volume(actor)) {
                sweep_.push_back(actor);
                in |= InSweep;
                if (can_block) {
                    sweep_gates_.push_back({actor, block->offset, block->bool_mask, place});
                    in |= InSweepGates;
                }
            }
        }
        motion_.push_back(actor);
        places_.push_back(place);
        if (aimed(actor, place)) {
            aims_.push_back({actor, place});
            in |= InAims;
        }
        return in;
    }

    // Brings the lists to the actors of now. The head of the list that has not
    // changed stays where it is. Behind it an actor that was here takes his
    // records along, and only a new one is looked at.
    void follow_actors(World& w) {
        const std::vector<Object*>& now = w.actors();
        const size_t both = std::min(listed_.size(), now.size());
        const size_t head = size_t(std::mismatch(now.begin(), now.begin() + std::ptrdiff_t(both), listed_.begin()).first - now.begin());
        size_t behind[5]{};
        for (size_t i = head; i < lists_of_.size(); ++i)
            for (int k = 0; k < 5; ++k) behind[k] += lists_of_[i] >> k & 1;
        // The records behind the head, taken out in their order.
        const auto take = [](auto& list, size_t count) {
            std::decay_t<decltype(list)> tail(list.end() - std::ptrdiff_t(count), list.end());
            list.resize(list.size() - count);
            return tail;
        };
        const auto motion = take(motion_, behind[0]);
        const auto places = take(places_, behind[0]);
        const auto sweep = take(sweep_, behind[1]);
        const auto block = take(block_gates_, behind[2]);
        const auto sweep_gates = take(sweep_gates_, behind[3]);
        const auto aims = take(aims_, behind[4]);
        const std::vector<Object*> was(listed_.begin() + std::ptrdiff_t(head), listed_.end());
        const std::vector<uint8_t> lists(lists_of_.begin() + std::ptrdiff_t(head), lists_of_.end());
        listed_.resize(head);
        lists_of_.resize(head);
        size_t at[5]{}, i = 0;
        const auto pass = [&](bool stays) {
            const uint8_t in = lists[i++];
            if (in & InMotion) {
                if (stays) { motion_.push_back(motion[at[0]]); places_.push_back(places[at[0]]); }
                ++at[0];
            }
            if (in & InSweep) { if (stays) sweep_.push_back(sweep[at[1]]); ++at[1]; }
            if (in & InBlock) { if (stays) block_gates_.push_back(block[at[2]]); ++at[2]; }
            if (in & InSweepGates) { if (stays) sweep_gates_.push_back(sweep_gates[at[3]]); ++at[3]; }
            if (in & InAims) { if (stays) aims_.push_back(aims[at[4]]); ++at[4]; }
            return in;
        };
        // An actor that is not found ahead counts as new, which is right for
        // any actor and only costs the look. The search is bounded.
        size_t search = 4096;
        for (size_t j = head; j < now.size(); ++j) {
            size_t k = i;
            while (k < was.size() && was[k] != now[j] && search) ++k, --search;
            const bool found = k < was.size() && was[k] == now[j];
            if (found) while (i < k) pass(false);
            lists_of_.push_back(found ? pass(true) : list_actor(now[j]));
            listed_.push_back(now[j]);
        }
    }

#if ME_HOST_CHECKS
    // The kept lists and the records of who is in them have to be the ones that
    // a new walk makes. The next change starts from both.
    void check_motion(World& w) {
        const auto motion = motion_, sweep = sweep_;
        const auto block = block_gates_, sweep_gates = sweep_gates_;
        const auto places = places_;
        const auto listed = listed_;
        const auto lists_of = lists_of_;
        const auto aims = aims_;  // check_aims() looks at these
        const auto epoch = motion_write_epoch_;
        motion_revision_ = ~uint64_t(0);
        motion_candidates(w, false);
        motion_write_epoch_ = epoch;
        ++g_touch_gate_audit.lists;
        g_touch_gate_audit.listed += motion.size();
        if (motion != motion_ || sweep != sweep_ || places != places_ || block != block_gates_ || sweep_gates != sweep_gates_ ||
            listed != listed_ || !std::equal(lists_of.begin(), lists_of.end(), lists_of_.begin(), lists_of_.end(),
                                             [](uint8_t a, uint8_t b) { return !((a ^ b) & ~InAims); }))
            throw std::logic_error("a store changed the actors of a trace unseen");
        aims_ = aims;
        lists_of_ = lists_of;
    }

#endif
    // Keep an ordered superset independent of the touch grid. In particular
    // world geometry and volumes can both participate in a destination test.
    static bool destinations(World& w, size_t first, std::vector<uint32_t>& slots,
                             const ActorShape& moved, bool encroach) {
        auto* index = w.touch_broadphase_.get();
        if (!index || !index->index_destinations(w)) return false;
        index->sync(w);
        if (index->duplicate_ || !index->destinations_.ready) return false;
        const bool counted = !destinations_slow && counts_stores(w);
        index->destinations_.collect(first, slots, moved, encroach, counted ? settled_stores(w) : UINT64_MAX);
#if ME_HOST_CHECKS
        static const bool check = std::getenv("ME_CHECK_DESTINATIONS") != nullptr;
        if (check && counted) {
            struct Audit {
                unsigned long long scans = 0, kept = 0, lent = 0, slots = 0, differences = 0;
                ~Audit() {
                    std::fprintf(stderr, "ME_CHECK_DESTINATIONS scans=%llu kept=%llu lent=%llu slots=%llu differences=%llu\n",
                                 scans, kept, lent, slots, differences);
                }
            };
            static Audit audit;
            static uint64_t before = UINT64_MAX;
            const uint64_t now = settled_stores(w);
            std::vector<uint32_t> all;
            index->destinations_.collect(first, all, moved, encroach);
            ++audit.scans;
            audit.kept += now == before && now != UINT64_MAX;
            audit.lent += now == UINT64_MAX;
            audit.slots += all.size();
            audit.differences += all != slots;
            before = now;
        }
#endif
        return true;
    }

    // Candidate actor-list slots for one query, ascending and unique. False
    // means the caller must scan the whole list.
    bool collect(World& w, const ActorShape& query, bool volumes,
                 const std::set<Object*>& touching, std::vector<uint32_t>& slots, bool resumed) {
        sync(w);
        if (duplicate_) return false;
        const CellRect cells = shape_cells(query);
        if (!query.valid() || cells.empty()) return false;
        slots.clear();
        if (volumes) {
            // Map nodes survive insertions. sync() refreshes every binding after
            // an erase and discards the entire index on unload. Never prune
            // an uncached volume: its first visit establishes the legacy shape.
            // Poll raw stores on the first volume query of a world tick.
            // Even a zero pivot can change outside the old grid cells.
            if (pivot_frame_ != w.frame()) {
                pivot_frame_ = w.frame();
                for (const uint32_t id : pivot_ids_) {
                    const auto& e = entries_[id];
                    if (e.volume && e.volume->pivot_changed(e.actor)) {
                        cached_volume_shape(w, e.actor);
                        refresh_volume(id);
                    }
                }
            }
            const auto consider = [&](uint32_t id) {
                const auto& e = entries_[id];
                if (!e.volume || shapes_overlap(query, e.volume->shape)) slots.push_back(e.slot);
            };
            for (const uint32_t id : volume_fallback_) consider(id);
            volume_grid_.gather(cells, consider);
        } else {
            poll(w, resumed);
            gather(touch_grid_, touch_fallback_, cells, slots);
            // An existing pair must separate in actor-list order even when the
            // other actor is now far from the pawn.
            for (Object* other : touching) {
                const uint32_t e = map_.find(other);
                if (e != kNil) slots.push_back(entries_[e].slot);
            }
        }
        std::sort(slots.begin(), slots.end());
        slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
        return true;
    }

    // Only successfully decoded models enter this table. Destination boxes
    // require the exact primary model. A point probe just needs a valid fallback.
    static Object* captured_model(const World& w, Object* owner) {
        auto* model = object_prop(owner, Brush);
        return w.volume_model_bounds_.count(model) ? model : nullptr;
    }

    static bool has_captured_brush(const World& w, Object* volume) {
        if (captured_model(w, volume)) return true;
        auto* component = collision_component(volume);
        return class_contains(component, BrushComp) && captured_model(w, component);
    }

    // The legacy pass caches a volume shape on its first visit; bin the
    // volume by that shape from then on.
    void learn_volume(World& w, size_t slot) {
        if (revision_ != w.actor_list_revision() || slot >= slot_entry_.size()) return;
        const uint32_t e = slot_entry_[slot];
        if (e != kNil && entries_[e].kind == Kind::Volume && !entries_[e].volume)
            refresh_volume(e);
    }

    // Check mode: the snapshot must equal the live list after sync.
    bool list_matches(const World& w) const {
        return list_.size() == w.actors().size() &&
               std::equal(list_.begin(), list_.end(), w.actors().begin());
    }

    TouchBroadphaseMode mode;
    uint64_t checks = 0;

private:
    enum class Kind : uint8_t { Ignored, Touch, Volume, Excluded };
    enum class Bin : uint8_t { None, Cells, Fallback };

    bool index_destinations(World& w) const {
        return !teleport_full &&
               (mode == TouchBroadphaseMode::Check || w.linker().profile() == GameProfile::MirrorsEdge);
    }

    // Re-read the evidence for each omitted slot on every pass,
    // including writes through raw VM addresses which don't bump an epoch.
    struct Destinations {
        struct Disabled {
            const uint8_t* flags;
            uint32_t mask, slot;
        };
        struct Unsupported {
            const uint8_t* link;
            Object* component;
            uint32_t slot;
        };
        // A primary brush with captured model bounds wins over all actor
        // fallbacks. A disjoint box is conclusive only while the inputs to
        // collision_actor_transform and the two links still match.
        struct BrushBox {
            uint32_t slot;
            Object* actor;
            Object* component;
            Object* model;
            const Property* primary;
            const Property* brush;
            int32_t offsets[5];
            uint32_t pose[13];
            ActorShape bounds;

            bool bind(World& w, const CollisionClass& cls) {
                primary = cls.fields[CollisionComponent];
                component = object_prop(actor, primary);
                if (!class_contains(component, BrushComp) || class_contains(component, CylinderComp) ||
                    class_contains(component, BoxComp)) return false;
                brush = own_prop(component, Brush);
                model = captured_model(w, component);
                if (!model) return false;
                constexpr FieldId vectors[] = {Location, Rotation, PrePivot, DrawScale3D};
                for (int i = 0; i < 4; ++i) {
                    const auto* p = cls.fields[vectors[i]];
                    if (!p || p->pk != PropKind::Struct || p->size() < 12) return false;
                    offsets[i] = p->offset;
                    std::memcpy(pose + i * 3, actor->props + p->offset, 12);
                }
                const auto* scale = cls.fields[DrawScale];
                if (!scale || scale->pk != PropKind::Float) return false;
                offsets[4] = scale->offset;
                pose[12] = load(actor->props + scale->offset);
                bounds = actor_shape(w, actor);
                return bounds.kind == ActorShape::Kind::Bounds;
            }

            bool relinked() const { return object_prop(actor, primary) != component; }
            bool possible(const ActorShape& moved, bool encroach) const {
                if (relinked()) return true;
                // in_world_geometry excludes every primary brush here.
                if (encroach) return false;
                if (!moved.valid() || shapes_overlap(moved, bounds) ||
                    object_prop(component, brush) != model) return true;
                for (int i = 0; i < 4; ++i)
                    if (std::memcmp(pose + i * 3, actor->props + offsets[i], 12)) return true;
                return pose[12] != load(actor->props + offsets[4]);
            }
        };
        std::vector<BrushBox> brushes;
        bool ready = false;
        std::vector<Disabled> disabled;
        std::vector<Unsupported> unsupported;
        std::vector<uint32_t> candidates;
        // The slots whose gate had changed when it was last read, in no order, and the stores counted by then. Each
        // word of a gate is one of the counted fields, so without another store the answer is the same.
        mutable std::vector<uint32_t> woken, woken_brushes;
        mutable uint64_t woken_at = UINT64_MAX;

        // `stays` has None for the actors that were released. If another one
        // names an object that goes, all of it is made again.
        template<class Gone>
        void leave(const std::vector<Object*>& stays, Gone gone) {
            for (const auto& box : brushes)
                if (stays[box.slot] && (gone(box.component) || gone(box.model))) ready = false;
            for (const auto& gate : unsupported)
                if (stays[gate.slot] && gone(gate.component)) ready = false;
        }

        // The actors that stay keep their order. Their slots are now `moved`.
        void renumber(size_t first, const std::vector<uint32_t>& moved) {
            woken_at = UINT64_MAX;
            const auto compact = [&](auto& list, auto slot_of) {
                auto out = std::lower_bound(list.begin(), list.end(), first,
                    [&](auto& gate, size_t slot) { return slot_of(gate) < slot; });
                for (auto it = out; it != list.end(); ++it) {
                    const uint32_t slot = moved[slot_of(*it)];
                    if (slot == kNil) continue;
                    if (out != it) *out = *it;
                    slot_of(*out++) = slot;
                }
                list.erase(out, list.end());
            };
            const auto slot_of = [](auto& gate) -> uint32_t& { return gate.slot; };
            compact(brushes, slot_of);
            compact(disabled, slot_of);
            compact(unsupported, slot_of);
            compact(candidates, [](uint32_t& slot) -> uint32_t& { return slot; });
        }

        void truncate(size_t first) {
            woken_at = UINT64_MAX;
            while (!brushes.empty() && brushes.back().slot >= first) brushes.pop_back();
            while (!disabled.empty() && disabled.back().slot >= first) disabled.pop_back();
            while (!unsupported.empty() && unsupported.back().slot >= first) unsupported.pop_back();
            while (!candidates.empty() && candidates.back() >= first) candidates.pop_back();
        }

        void append(World& w, Object* actor, uint32_t slot) {
            woken_at = UINT64_MAX;
            if (!actor || !actor->cls || !actor->props || is_level_streaming_volume(actor)) return;
            const auto& cls = collision_class(actor->cls);
            const auto* flag = cls.fields[CollideActors];
            if (!flag || flag->pk != PropKind::Bool) return;
            if (!bool_prop(actor, flag)) {
                disabled.push_back({actor->props + flag->offset, flag->bool_mask, slot});
                return;
            }
            // A non-null primary wins over both cylinder links. Guard its
            // identity only when the actor itself has no fallback bounds.
            if (!cls.fields[CollisionRadius] && !cls.fields[CollisionHeight] && !cls.fields[Brush]) {
                const auto* link = cls.fields[CollisionComponent];
                if (auto* comp = object_prop(actor, link); comp && comp->cls) {
                    const auto& c = collision_class(comp->cls);
                    if (!c.types[CylinderComp] && !c.types[BoxComp] && !c.types[BrushComp]) {
                        unsupported.push_back({actor->props + link->offset, comp, slot});
                        return;
                    }
                }
            }
            BrushBox box{};
            box.slot = slot;
            box.actor = actor;
            if (box.bind(w, cls)) brushes.push_back(box);
            else candidates.push_back(slot);
        }

        // A callback can change any later gate through a raw pointer. The
        // earlier slots have already been visited in this snapshot.
        template<class Gates, class Changed>
        static void gather(const Gates& gates, size_t first, std::vector<uint32_t>& slots, Changed changed) {
            auto gate = gates.begin();
            if (first) gate = std::lower_bound(gate, gates.end(), first,
                [](const auto& g, size_t slot) { return g.slot < slot; });
            // Overlap four independent property loads in the common case.
            while (gates.end() - gate >= 4) {
                if (changed(gate[0]) | changed(gate[1]) | changed(gate[2]) | changed(gate[3])) {
                    for (int i = 0; i < 4; ++i)
                        if (changed(gate[i])) slots.push_back(gate[i].slot);
                }
                gate += 4;
            }
            for (; gate != gates.end(); ++gate)
                if (changed(*gate)) slots.push_back(gate->slot);
        }

        void read_gates(size_t first, std::vector<uint32_t>& slots) const {
            gather(disabled, first, slots, [](const Disabled& gate) {
                return (load(gate.flags) & gate.mask) != 0;
            });
            gather(unsupported, first, slots, [](const Unsupported& gate) {
                Object* current;
                std::memcpy(&current, gate.link, sizeof current);
                return current != gate.component;
            });
        }

        // `stores` counts the stores into the words of the gates, UINT64_MAX when it is not known.
        void collect(size_t first, std::vector<uint32_t>& slots, const ActorShape& moved, bool encroach,
                     uint64_t stores = UINT64_MAX) const {
            auto begin = candidates.begin();
            if (first) begin = std::lower_bound(begin, candidates.end(), first);
            slots.assign(begin, candidates.end());
            const size_t count = slots.size();
            const bool counted = stores != UINT64_MAX;
            if (counted) {
                if (woken_at != stores) {
                    woken.clear();
                    woken_brushes.clear();
                    read_gates(0, woken);
                    for (const auto& box : brushes)
                        if (box.relinked()) woken_brushes.push_back(box.slot);
                    woken_at = stores;
                }
                for (const uint32_t slot : woken)
                    if (slot >= first) slots.push_back(slot);
            } else {
                read_gates(first, slots);
            }
            if (counted && encroach) {
                // Only another primary component makes a brush possible here.
                for (const uint32_t slot : woken_brushes)
                    if (slot >= first) slots.push_back(slot);
            } else if (!brushes.empty()) {
                auto it = brushes.begin();
                if (first) it = std::lower_bound(it, brushes.end(), first,
                    [](const BrushBox& box, size_t slot) { return box.slot < slot; });
                for (; it != brushes.end(); ++it)
                    if (it->possible(moved, encroach)) slots.push_back(it->slot);
            }
            if (slots.size() != count) std::sort(slots.begin(), slots.end());
        }
    } destinations_;

    // One watched word. Bool fields compare only their own bit.
    struct Word {
        const uint8_t* address;
        uint32_t mask;
        uint32_t value;
    };

    // A single false bCollideActors or true bWorldGeometry suffices to
    // exclude a placed actor. Keep only the decisive bit until it changes.
    // This is the common case (thousands of non-touching level actors).
    struct Exclusion {
        const uint8_t* address;
#ifdef __vita__
        // A 32-bit address space cannot hold 2^31 Entry records. Keep
        // the gate and index in one word for the full-list polling pass.
        uint32_t mask;
        uint32_t id : 31;
        uint32_t world_geometry : 1;
#else
        uint32_t mask, id;
        bool world_geometry;
#endif

        bool unchanged() const {
            return bool(load(address) & mask) == world_geometry;
        }
    };
    // Actor: CollideActors, WorldGeometry, three component pointers, Location,
    // CollisionRadius, CollisionHeight, Brush. Component: cylinder size
    // or box extent. Pointers take two words on a 64-bit host.
    static constexpr int kPointerWords = int(sizeof(void*) / 4);
    uint64_t motion_revision_ = ~uint64_t(0), motion_epoch_ = 0, motion_generation_ = 0;
    uint64_t motion_write_epoch_ = 0;
    std::vector<Object*> motion_, sweep_;
    std::vector<BlockGate> block_gates_, sweep_gates_;
    std::vector<Aim> aims_;
    std::vector<const Object*> aim_stores_;  // actors to look at before aims_ is used
    bool aim_lent_ = false;
    std::vector<CylinderPlace> places_;
    std::vector<Object*> listed_;     // the actors that the lists were made from
    std::vector<uint8_t> lists_of_;   // and the lists that each of them is in
    bool recorded_ = false;           // the two above belong to the lists
    static constexpr int kMaxWords = 10 + 4 * kPointerWords;

    struct Entry {
        Object* actor = nullptr;
        uint32_t slot = 0;
        uint32_t fallback_at = kNil;
        Kind kind = Kind::Ignored;
        Bin bin = Bin::None;
        const CachedVolumeShape* volume = nullptr;
        CellRect cells;
    };

    // Full observations for actors that can participate in the touch pass.
    struct Watch {
        uint32_t id = 0;
        uint8_t words = 0;
        bool shape = false;
        const Object* component = nullptr;  // whose own words it reads
        Word flags[2]{};
        std::unique_ptr<Word[]> more;

        bool changed() const {
            if (!words) return false;
            if ((load(flags[0].address) & flags[0].mask) != flags[0].value) return true;
            if (words == 1) return false;
            if ((load(flags[1].address) & flags[1].mask) != flags[1].value) return true;
            // All remaining observations are full words. Keep pointer checks
            // ahead of reads through the component they guard.
            for (int i = 2; i < words; ++i)
                if (load(more[i - 2].address) != more[i - 2].value) return true;
            return false;
        }
    };

    static uint32_t load(const uint8_t* address) {
        uint32_t v;
        std::memcpy(&v, address, 4);
        return v;
    }

    // Recorders mirror bool_prop/float_prop/object_prop and log the words
    // they read.
    struct Recorder {
        Watch& watch;
        void word(const uint8_t* address, uint32_t mask) {
            const int i = watch.words++;
            if (i == 2 && !watch.more) watch.more.reset(new Word[kMaxWords - 2]);
            Word& slot = i < 2 ? watch.flags[i] : watch.more[i - 2];
            slot = Word{address, mask, load(address) & mask};
        }
        bool flag(Object* o, FieldId id) {
            Property* p = own_prop(o, id);
            if (!p || p->pk != PropKind::Bool || !o->props) return false;
            const uint8_t* a = o->props + p->offset;
            // UE3 packs adjacent flags. A single comparison can watch both
            // gates without reacting to unrelated bits in the same word.
            if (watch.words == 1 && watch.flags[0].address == a) {
                watch.flags[0].mask |= p->bool_mask;
                watch.flags[0].value = load(a) & watch.flags[0].mask;
            } else {
                word(a, p->bool_mask);
            }
            return bool_get(p, a);
        }
        Object* object(Object* o, FieldId id) {
            Property* p = own_prop(o, id);
            if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component) || !o->props)
                return nullptr;
            const uint8_t* a = o->props + p->offset;
            for (int i = 0; i < kPointerWords; ++i) word(a + 4 * i, ~0u);
            Object* v = nullptr;
            std::memcpy(&v, a, sizeof v);
            return v;
        }
        void number(Object* o, FieldId id) {
            Property* p = own_prop(o, id);
            if (p && p->pk == PropKind::Float && o->props && p->size() >= 4)
                word(o->props + p->offset, ~0u);
        }
        void vector(Object* o, FieldId id) {
            Property* p = own_prop(o, id);
            if (p && p->pk == PropKind::Struct && p->size() >= 12 && o->props)
                for (int i = 0; i < 3; ++i) word(o->props + p->offset + 4 * i, ~0u);
        }
    };

    bool current() const {
        return epoch_ == g_touch_epoch &&
               (linker_generation_ == object_generation() || left_generation_ == object_generation());
    }

    void release_all(const ObjectSet& removed) {
        const auto gone = [&](const Object* o) { return o && removed.count(o) != 0; };
        for (size_t slot = 0; slot < list_.size(); ++slot) {
            const uint32_t id = slot_entry_[slot];
            if (id == kNil) continue;
            const Entry& e = entries_[id];
            const Object* measured = e.kind == Kind::Touch ? watches_[touch_at(id)].component
                                   : e.kind == Kind::Volume && e.volume ? e.volume->shape.component : nullptr;
            if (!gone(e.actor) && !gone(measured)) continue;
            release(id);
            slot_entry_[slot] = kNil;
            list_[slot] = nullptr;
        }
        if (destinations_.ready) destinations_.leave(list_, gone);
        revision_ = kLeft;
    }

    // Recompute one touch actor from live data and record what it read.
    // Eligibility gates come first, so an actor that cannot collide is
    // compared on one word. The words of the bounds come before any read
    // through a component pointer, so a changed pointer is seen before the old
    // component is dereferenced.
    void refresh_touch(World& w, Watch& watch) {
        const uint32_t id = watch.id;
        Entry& e = entries_[id];
        Object* actor = e.actor;
        watch.words = 0;
        watch.shape = false;
        watch.component = nullptr;
        Recorder r{watch};
        Bin bin = Bin::None;
        CellRect cells;
        if (r.flag(actor, CollideActors) && !r.flag(actor, WorldGeometry)) {
            Object* primary = r.object(actor, CollisionComponent);
            if (!primary || (!class_contains(primary, StaticMesh) &&
                             !class_contains(primary, BrushComp))) {
                watch.shape = true;
                // Record only the selected component path. Replacing or
                // clearing any higher-priority pointer rebuilds this watch.
                Object* comp = primary;
                if (!comp) comp = r.object(actor, CollisionCylinder);
                if (!comp) comp = r.object(actor, CylinderComponent);
                watch.component = comp;
                Object* brush = r.object(actor, Brush);
                r.vector(actor, Location);
                // Watch the component dimensions even when invalid: making
                // them valid can supersede an actor-level cylinder.
                if (class_contains(comp, CylinderComp)) {
                    r.number(comp, CollisionRadius);
                    r.number(comp, CollisionHeight);
                } else if (class_contains(comp, BoxComp)) {
                    r.vector(comp, BoxExtent);
                }
                r.number(actor, CollisionRadius);
                r.number(actor, CollisionHeight);
                // Brush bounds also depend on the transform and on package data
                // that can be released. Those actors are always candidates.
                if (brush || class_contains(comp, BrushComp)) {
                    bin = Bin::Fallback;
                } else {
                    const ActorShape shape = actor_shape(w, actor);
                    if (shape.valid()) {
                        cells = shape_cells(shape);
                        bin = cells.empty() ? Bin::Fallback : Bin::Cells;
                    } else if (secondary_cylinder(w, actor, false)) {
                        bin = Bin::Fallback;  // a weapon on the ground: few, so never worth a watch of the cylinder
                    }
                }
            }
        }
        place(e, id, bin, cells, touch_grid_, touch_fallback_);
    }

    void refresh_volume(uint32_t id) {
        Entry& e = entries_[id];
        const auto cached = g_volume_shapes.find(e.actor);
        Bin bin = Bin::Fallback;  // until the first legacy visit caches it
        CellRect cells;
        e.volume = cached == g_volume_shapes.end() ? nullptr : &cached->second;
        if (e.volume) {
            bin = Bin::None;
            if (cached->second.shape.valid()) {
                cells = shape_cells(cached->second.shape);
                bin = cells.empty() ? Bin::Fallback : Bin::Cells;
            }
        }
        place(e, id, bin, cells, volume_grid_, volume_fallback_);
    }

    void place(Entry& e, uint32_t id, Bin bin, const CellRect& cells, TouchGrid& grid,
               std::vector<uint32_t>& fallback) {
        if (bin == e.bin && (bin != Bin::Cells || cells == e.cells)) return;
        unplace(e, grid, fallback);
        e.bin = bin;
        if (bin == Bin::Cells) {
            e.cells = cells;
            grid.insert(id, cells);
        } else if (bin == Bin::Fallback) {
            e.fallback_at = uint32_t(fallback.size());
            fallback.push_back(id);
        }
    }

    void unplace(Entry& e, TouchGrid& grid, std::vector<uint32_t>& fallback) {
        if (e.bin == Bin::Cells) {
            grid.remove(uint32_t(&e - entries_.data()), e.cells);
        } else if (e.bin == Bin::Fallback) {
            const uint32_t last = fallback.back();
            fallback[e.fallback_at] = last;
            entries_[last].fallback_at = e.fallback_at;
            fallback.pop_back();
            e.fallback_at = kNil;
        }
        e.bin = Bin::None;
        e.cells = CellRect{};
    }

    void watch_actor(World& w, uint32_t id) {
        entries_[id].kind = Kind::Touch;
        touch_at(id) = uint32_t(watches_.size());
        watches_.emplace_back();
        watches_.back().id = id;
        refresh_touch(w, watches_.back());
    }

    void remove_exclusion(uint32_t at) {
        exclusions_[at] = exclusions_.back();
        touch_at(exclusions_[at].id) = at;
        exclusions_.pop_back();
    }

    void poll(World& w, bool resumed) {
        // The gates of an excluded shape depend only on the two flags and the
        // primary component pointer. Scan them all after a counted store into
        // one of them, when the list of actors changes, and after callbacks.
        // Always compare live shape words, including raw Location writes and
        // size changes. Without the count, scan at the first check of a tick
        // too, and at each one outside the loop of the actors.
        const bool counted = counts_stores(w), batch = w.iterating_me_actors_;
        const bool full = resumed || (counted ? gate_stores_ != g_collision_stores || gate_revision_ != revision_
                                              : !batch || poll_frame_ != w.frame() || poll_epoch_ != g_motion_write_epoch);
#if ME_HOST_CHECKS
        if (counted && check_touch_gates()) {
            ++g_touch_gate_audit.polls;
            g_touch_gate_audit.full += full;
            if (!full) check_gates();
        }
#endif
        if (full) {
            for (uint32_t i = 0; i < exclusions_.size();) {
#if defined(__GNUC__) || defined(__clang__)
                if (i + 19 < exclusions_.size()) {
                    for (int j = 16; j < 20; ++j) __builtin_prefetch(exclusions_[i + j].address, 0, 1);
                }
#endif
                // Independent loads let the CPU overlap misses across actor
                // property blocks. On any change keep the scalar swap/retry.
                const auto* group = &exclusions_[i];
                if (i + 4 <= exclusions_.size() &&
                    (group[0].unchanged() & group[1].unchanged() &
                     group[2].unchanged() & group[3].unchanged())) {
                    i += 4;
                    continue;
                }
                const auto& gate = *group;
                if (gate.unchanged()) {
                    ++i;
                    continue;
                }
                // Promote once, reading all current flags and shape words.
                // Removal swaps the last entry into i, so retry this slot.
                const uint32_t id = gate.id;
                remove_exclusion(i);
                watch_actor(w, id);
            }
            shape_slots_.clear();
            for (uint32_t slot = 0; slot < watches_.size(); ++slot) {
#if defined(__GNUC__) || defined(__clang__)
                // The first observation belongs to the actor itself. Never
                // prefetch component fields before validating their pointers.
                constexpr size_t ahead = 12;
                if (slot + ahead < watches_.size() && watches_[slot + ahead].words)
                    __builtin_prefetch(watches_[slot + ahead].flags[0].address, 0, 1);
#endif
                Watch& watch = watches_[slot];
                if (watch.changed()) refresh_touch(w, watch);
                if ((batch || counted) && watch.shape) shape_slots_.push_back(slot);
            }
        } else {
            for (const uint32_t slot : shape_slots_) {
                Watch& watch = watches_[slot];
                if (watch.changed()) refresh_touch(w, watch);
            }
        }
        poll_frame_ = batch ? w.frame() : -1;
        poll_epoch_ = g_motion_write_epoch;
        if (full && counted) {
            gate_stores_ = settled_stores(w);
            gate_revision_ = revision_;
        }
    }

#if ME_HOST_CHECKS
    void check_gates() const {
        g_touch_gate_audit.gates += exclusions_.size() + watches_.size() - shape_slots_.size();
        for (const auto& gate : exclusions_)
            if (!gate.unchanged())
                throw std::logic_error("a store opened a touch gate unseen: " + entries_[gate.id].actor->path());
        for (const auto& watch : watches_)
            if (!watch.shape && watch.changed())
                throw std::logic_error("a store changed a touch gate unseen: " + entries_[watch.id].actor->path());
    }
#endif

    void gather(const TouchGrid& grid, const std::vector<uint32_t>& fallback,
                const CellRect& cells, std::vector<uint32_t>& slots) const {
        for (const uint32_t id : fallback) slots.push_back(entries_[id].slot);
        grid.gather(cells, [&](uint32_t id) { slots.push_back(entries_[id].slot); });
    }

    uint32_t add(World& w, Object* actor, uint32_t slot) {
        uint32_t id;
        if (!free_ids_.empty()) {
            id = free_ids_.back();
            free_ids_.pop_back();
        } else {
            id = uint32_t(entries_.size());
            entries_.emplace_back();
        }
        Entry& e = entries_[id];
        e = Entry{};
        e.actor = actor;
        e.slot = slot;
        if (!map_.insert(actor, id)) duplicate_ = true;
        if (!actor || !actor->props || !actor->cls || is_level_streaming_volume(actor)) {
            e.kind = Kind::Ignored;
        } else if (is_volume(actor)) {
            e.kind = Kind::Volume;
            if (own_prop(actor, PrePivot)) {
                touch_at(id) = uint32_t(pivot_ids_.size());
                pivot_ids_.push_back(id);
            }
            refresh_volume(id);
        } else {
            const auto& cls = collision_class(actor->cls);
            const bool collides = bool_prop(actor, cls.fields[CollideActors]);
            const auto* gate = cls.fields[collides ? WorldGeometry : CollideActors];
            if (gate && gate->pk == PropKind::Bool && (!collides || bool_prop(actor, gate))) {
                e.kind = Kind::Excluded;
                touch_at(id) = uint32_t(exclusions_.size());
                exclusions_.push_back({actor->props + gate->offset, gate->bool_mask, id, collides});
            } else {
                watch_actor(w, id);
            }
        }
        return id;
    }

    void release(uint32_t id) {
        Entry& e = entries_[id];
        if (e.kind == Kind::Touch) {
            unplace(e, touch_grid_, touch_fallback_);
            const uint32_t at = touch_at(id);
            if (at + 1 != watches_.size()) {
                watches_[at] = std::move(watches_.back());
                touch_at(watches_[at].id) = at;
            }
            watches_.pop_back();
        } else if (e.kind == Kind::Excluded) {
            remove_exclusion(touch_at(id));
        } else if (e.kind == Kind::Volume) {
            unplace(e, volume_grid_, volume_fallback_);
            if (touch_at(id) != kNil) {
                const auto at = touch_at(id);
                pivot_ids_[at] = pivot_ids_.back();
                touch_at(pivot_ids_[at]) = at;
                pivot_ids_.pop_back();
            }
        }
        touch_at(id) = kNil;
        map_.erase(e.actor, id);
        e = Entry{};
        free_ids_.push_back(id);
    }

    uint32_t& touch_at(uint32_t id) {
        if (touch_pos_.size() <= id) touch_pos_.resize(entries_.size(), kNil);
        return touch_pos_[id];
    }

    // Bring the entries in step with the actor list. Kept actors keep their
    // entries and bins; only their slot numbers move. Spawned actors are
    // appended and destroyed ones released, so neither rebuilds the index.
    //
    // Entries are keyed by Object pointer and watch raw addresses inside
    // property blocks, so they must not outlive the objects. A level that
    // leaves and the collection of destroyed actors name what they free to
    // leave(), which releases those entries first. A linker that is destroyed
    // with its objects changes object_generation(), and the next sync starts
    // from nothing without reading any old entry. A freed address reused by a
    // new actor or component can therefore never match a kept entry.
    // Object::id is recycled by the linker too, so it is no better key.
    void sync(World& w) {
#if ME_HOST_CHECKS
        if (check_level_index && !full_build_) {
            const bool same = revision_ == w.actor_list_revision() && epoch_ == g_touch_epoch;
            update(w);
            if (!same || checked_generation_ != linker_generation()) check_index(w);
            checked_generation_ = linker_generation();
            return;
        }
#endif
        update(w);
    }

#if ME_HOST_CHECKS
    // The kept index has to answer like one built from nothing. An entry whose
    // watched words have changed is brought up to date by the next poll.
    void check_index(World& w) {
        auto& audit = g_level_index_audit;
        ++audit.checks;
        check_collision_classes();
        if (duplicate_) return;
        TouchBroadphase full(mode);
        full.full_build_ = true;
        full.sync(w);
        const auto fail = [&](size_t slot, const char* what) {
            throw std::logic_error(std::string("kept touch index: ") + what + " of " +
                                   (list_[slot] ? list_[slot]->path() : std::string("None")));
        };
        if (!list_matches(w) || entries_.size() - free_ids_.size() != list_.size())
            throw std::logic_error("kept touch index: another list of actors");
        const auto waits = [](const TouchBroadphase& index, uint32_t id) {
            const Kind kind = index.entries_[id].kind;
            if (kind == Kind::Excluded) return !index.exclusions_[index.touch_pos_[id]].unchanged();
            return kind == Kind::Touch && index.watches_[index.touch_pos_[id]].changed();
        };
        for (size_t slot = 0; slot < list_.size(); ++slot) {
            ++audit.actors;
            const uint32_t id = slot_entry_[slot], other = full.slot_entry_[slot];
            const Entry &a = entries_[id], &b = full.entries_[other];
            if (a.actor != list_[slot] || a.slot != slot || map_.find(a.actor) != id) fail(slot, "entry");
            if ((a.kind == Kind::Volume) != (b.kind == Kind::Volume) ||
                (a.kind == Kind::Ignored) != (b.kind == Kind::Ignored)) fail(slot, "kind");
            if (waits(*this, id)) { ++audit.waiting; continue; }
            if (a.bin != b.bin || a.volume != b.volume || (a.bin == Bin::Cells && !(a.cells == b.cells)))
                fail(slot, "place");
        }
        if (destinations_.ready != full.destinations_.ready) throw std::logic_error("kept touch index: destinations");
        if (!destinations_.ready) return;
        // Each query may keep more actors than a new index, never fewer.
        std::vector<uint32_t> kept, now;
        const auto query = [&](const ActorShape& shape, bool encroach) {
            ++audit.queries;
            destinations_.collect(0, kept, shape, encroach);
            full.destinations_.collect(0, now, shape, encroach);
            for (size_t i = 1; i < kept.size(); ++i)
                if (kept[i - 1] >= kept[i]) fail(kept[i], "order of the destination");
            for (const uint32_t slot : now)
                if (!std::binary_search(kept.begin(), kept.end(), slot)) fail(slot, "destination");
            audit.more += kept.size() - now.size();
        };
        query({}, false);
        for (size_t slot = 0; slot < list_.size(); slot += 1 + list_.size() / 16) {
            const ActorShape shape = actor_shape(w, list_[slot]);
            query(shape, false);
            query(shape, true);
        }
    }
    bool full_build_ = false;
    uint64_t checked_generation_ = UINT64_MAX;
#endif

    void update(World& w) {
        const bool reset = !current();
        linker_generation_ = object_generation();
        left_generation_ = UINT64_MAX;
        const bool volumes = volume_generation_ != g_volume_shape_generation;
        if (!reset && !volumes && revision_ == w.actor_list_revision()) return;
        poll_frame_ = -1;
        if (reset) {
#if ME_HOST_CHECKS
            touch_index_builds += !full_build_;
#endif
            gate_stores_ = UINT64_MAX;
            entries_.clear();
            free_ids_.clear();
            exclusions_.clear();
            watches_.clear();
            shape_slots_.clear();
            touch_pos_.clear();
            touch_fallback_.clear();
            volume_fallback_.clear();
            pivot_ids_.clear();
            pivot_frame_ = -1;
            touch_grid_.clear();
            volume_grid_.clear();
            map_.clear();
            list_.clear();
            slot_entry_.clear();
            duplicate_ = false;
            epoch_ = g_touch_epoch;
        }
        if (revision_ != w.actor_list_revision() || reset) {
            const std::vector<Object*>& now = w.actors();
            // The first pawn probe can index several thousand level actors.
            // Leave room for a factory burst without doubling the entire
            // table on the next spawn. Further growth stays geometric.
            if (reset) {
                const size_t capacity = now.size() + now.size() / 16;
                entries_.reserve(capacity);
                exclusions_.reserve(capacity);
                touch_pos_.reserve(capacity);
            }
            next_slot_entry_.assign(now.size(), kNil);
            size_t begin = 0;
            if (!departure_index_slow) {
                // Most changes are at the end of the list.
                const size_t both = std::min(list_.size(), now.size());
                while (begin < both && list_[begin] == now[begin] && slot_entry_[begin] != kNil) ++begin;
                std::copy_n(slot_entry_.begin(), begin, next_slot_entry_.begin());
            }
            size_t j = begin, prefix = begin;
            // Where each kept actor goes. New ones belong behind them all.
            bool in_order = !departure_index_slow && !reset && destinations_.ready;
            size_t first_new = SIZE_MAX;
            if (in_order) moved_.assign(list_.size(), kNil);  // read from `prefix` on
            const auto add_next = [&] {
                next_slot_entry_[j] = add(w, now[j], uint32_t(j));
                first_new = std::min(first_new, j++);
            };
            for (size_t i = begin; i < list_.size(); ++i) {
                const uint32_t id = slot_entry_[i];
                if (id == kNil) continue;  // released when it left
                // An actor that nobody knows came in before this one.
                if (!departure_index_slow)
                    while (j < now.size() && list_[i] != now[j] && map_.find(now[j]) == kNil) add_next();
                if (j < now.size() && list_[i] == now[j]) {
                    if (i == j) ++prefix;
                    // A new one in front of him: he left the list and came back.
                    // The destinations are then made again from `prefix` on.
                    in_order = in_order && first_new == SIZE_MAX;
                    if (in_order) moved_[i] = uint32_t(j);
                    entries_[id].slot = uint32_t(j);
                    next_slot_entry_[j++] = id;
                } else {
                    release(id);
                }
            }
            while (j < now.size()) add_next();
            // Preserve only the unchanged prefix. Reset clears list_ before
            // this loop, even if a new package reuses every address.
            if (!destinations_.ready) prefix = 0;
            destinations_.ready = index_destinations(w);
            if (in_order && destinations_.ready) {
                destinations_.renumber(prefix, moved_);
                prefix = std::min(first_new, now.size());
            } else {
                destinations_.truncate(prefix);
            }
            if (destinations_.ready)
                for (size_t i = prefix; i < now.size(); ++i)
                    destinations_.append(w, now[i], uint32_t(i));
            slot_entry_.swap(next_slot_entry_);
            list_.assign(now.begin(), now.end());
            revision_ = w.actor_list_revision();
            if (duplicate_) {
                // actors_ never holds an object twice; if it ever does, scan
                // the list until the next rebuild instead of guessing.
                epoch_ = ~g_touch_epoch;
            }
        }
        if (volumes) {
            for (uint32_t id : slot_entry_)
                if (entries_[id].kind == Kind::Volume) refresh_volume(id);
            volume_generation_ = g_volume_shape_generation;
        }
    }

    static constexpr uint64_t kLeft = UINT64_MAX;  // no list of actors has this revision
    inline static int alive_ = 0;                  // indexes, of all worlds
    uint64_t revision_ = UINT64_MAX;
    uint64_t left_generation_ = UINT64_MAX;        // the generation after the departure of what leave() named
    uint64_t epoch_ = UINT64_MAX;
    uint64_t linker_generation_ = UINT64_MAX;
    uint64_t volume_generation_ = UINT64_MAX;
    bool duplicate_ = false;
    std::vector<Entry> entries_;
    std::vector<uint32_t> free_ids_;
    int pivot_frame_ = -1;
    int poll_frame_ = -1;
    uint64_t poll_epoch_ = 0;
    uint64_t gate_stores_ = UINT64_MAX, gate_revision_ = UINT64_MAX;
    std::vector<Exclusion> exclusions_;
    std::vector<Watch> watches_;
    std::vector<uint32_t> touch_pos_, shape_slots_;
    std::vector<uint32_t> touch_fallback_, volume_fallback_, pivot_ids_;
    TouchGrid touch_grid_, volume_grid_;
    EntryMap map_;
    std::vector<Object*> list_;
    std::vector<uint32_t> slot_entry_, next_slot_entry_, moved_;
};

void DeleteTouchBroadphase::operator()(TouchBroadphase* index) const { delete index; }

bool parse_touch_broadphase(std::string_view value, TouchBroadphaseMode& mode) {
    if (value == "0") mode = TouchBroadphaseMode::Off;
    else if (value == "1") mode = TouchBroadphaseMode::On;
    else if (value == "check") mode = TouchBroadphaseMode::Check;
    else return false;
    return true;
}

void World::configure_touch_broadphase(TouchBroadphaseMode mode) {
    touch_broadphase_.reset(mode == TouchBroadphaseMode::Off ? nullptr : new TouchBroadphase(mode));
}

uint64_t World::touch_broadphase_checks() const {
    return touch_broadphase_ ? touch_broadphase_->checks : 0;
}

void actor_collision_note_aim(World& w, Object* actor, bool lent) { TouchBroadphase::aim_stored(w, actor, lent); }

const std::vector<Object*>& World::motion_candidates(bool pawn_sweep) {
    if (!touch_broadphase_ || linker().profile() != GameProfile::MirrorsEdge) return actors();
    return touch_broadphase_->motion_candidates(*this, pawn_sweep);
}

void capture_actor_brush_bounds(Object* actor) {
    if (!actor || !actor->props || bool_prop(actor, WorldGeometry)) return;
    auto capture = [](Object* model) {
        if (!model || !model->package || model->export_index < 0 ||
            model->package->released() || retained_actor_brush_bounds(model)) return;
        const auto bounds = model_bounds(model);
        if (!bounds.ok) return;
        model->package->actor_brush_bounds_.emplace(size_t(model->export_index),
            std::array<float, 7>{bounds.origin.x, bounds.origin.y, bounds.origin.z,
                                 bounds.extent.x, bounds.extent.y, bounds.extent.z, bounds.radius});
    };
    Object* component = collision_component(actor);
    if (class_contains(component, BrushComp)) capture(object_prop(component, Brush));
    capture(object_prop(actor, Brush));
}

const char* actor_shape_kind_name(ActorShape::Kind kind) {
    switch (kind) {
    case ActorShape::Kind::Cylinder: return "cylinder";
    case ActorShape::Kind::Box: return "box";
    case ActorShape::Kind::Bounds: return "bounds";
    default: return "none";
    }
}

bool actor_component_line_hit(World& world, Object* actor, Object* component,
                              const Vec3& start, const Vec3& end) {
    if (!component) return false;
    const auto shape = actor_shape(world, actor);
    if (shape.component == component && shape.valid()) return line_hits_primitive(shape, start, end);
    CollisionHit hit;
    auto* geometry = collision_world();
    return geometry && geometry->line_trace(start, end, {}, &hit, component, -2.f, false,
                                             SweepContact::Any) && hit.time < 1.f;
}

void World::capture_volume_model_bounds(const std::vector<Object*>& objects) {
    const Class* volume_class = lk_.find_class("Engine.Volume");
    if (!volume_class) return;
    const Class* streaming_class = lk_.find_class("Engine.LevelStreamingVolume");
    const Class* brush_class = lk_.find_class("Engine.BrushComponent");
    // The regular collision bindings intern names. Capturing at load time
    // must not change the order in which later packages introduce names.
    const Name brush{names().find("Brush")};
    const Name collision{names().find("CollisionComponent")};
    const auto get_object = [](Object* object, Name field) -> Object* {
        if (!object || !object->cls || !object->props || field.index == UINT32_MAX) return nullptr;
        const auto* prop = object->cls->find_prop(field);
        if (!prop || (prop->pk != PropKind::Object && prop->pk != PropKind::Component)) return nullptr;
        Object* value = nullptr;
        std::memcpy(&value, object->props + prop->offset, sizeof value);
        return value;
    };
    const auto capture = [&](Object* model) {
        if (!model || volume_model_bounds_.count(model)) return;
        const auto bounds = model_bounds(model);
        if (bounds.ok) volume_model_bounds_.emplace(model, bounds);
    };
    for (Object* actor : objects) {
        if (!actor || actor->kind != ObjKind::Object || !actor->props ||
            !actor->is_a(volume_class) || (streaming_class && actor->is_a(streaming_class))) continue;
        if (auto* component = get_object(actor, collision); component && brush_class && component->is_a(brush_class))
            capture(get_object(component, brush));
        capture(get_object(actor, brush));
    }
}

ActorShape actor_shape(World& w, Object* actor) {
    if (perf::on) perf::bump(perf::kActorShape);
    ActorShape s;
    if (!actor || !actor->props || !actor->cls) return s;
    const auto& cls = collision_class(actor->cls);
    if (const auto* p = cls.fields[Location])
        if (p->pk == PropKind::Struct && p->size() >= 12)
            std::memcpy(&s.location, actor->props + p->offset, 12);
    s.blocks = bool_prop(actor, cls.fields[BlockActors]);
    const auto set_bounds = [&](Object* model) {
        if (!model) return false;
        const auto found = w.volume_model_bounds_.find(model);
        return bounds_shape(actor, found != w.volume_model_bounds_.end() ? found->second : model_bounds(model), &s);
    };
    Object* comp = collision_component(actor, cls);
    if (comp && comp->cls) {
        s.component = comp;
        const auto& c = collision_class(comp->cls);
        if (c.types[CylinderComp]) {
            const float r = float_prop(comp, c.fields[CollisionRadius], 0.f);
            const float h = float_prop(comp, c.fields[CollisionHeight], 0.f);
            if (r > 0.01f && h > 0.01f) {
                s.kind = ActorShape::Kind::Cylinder;
                s.half_extent = Vec3{r, r, h};
                return s;
            }
        } else if (c.types[BoxComp]) {
            const auto* p = c.fields[BoxExtent];
            if (p && p->pk == PropKind::Struct && p->size() >= 12 && comp->props) {
                Vec3 e{};
                std::memcpy(&e, comp->props + p->offset, 12);
                if (e.x > 0.01f && e.y > 0.01f && e.z > 0.01f) {
                    s.kind = ActorShape::Kind::Box;
                    s.half_extent = e;
                    return s;
                }
            }
        } else if (c.types[BrushComp]) {
            if (set_bounds(object_prop(comp, c.fields[Brush]))) return s;
        }
    }
    // Some actors store the cylinder size on the actor itself.
    const float r = float_prop(actor, cls.fields[CollisionRadius], 0.f);
    const float h = float_prop(actor, cls.fields[CollisionHeight], 0.f);
    if (r > 0.01f && h > 0.01f) {
        s.kind = ActorShape::Kind::Cylinder;
        s.half_extent = Vec3{r, r, h};
        return s;
    }
    // A volume with a brush but no BrushComponent link still has its Model.
    set_bounds(object_prop(actor, cls.fields[Brush]));
    return s;
}

bool is_cylinder(const Object* component) {
    return component && component->cls && collision_class(component->cls).types[CylinderComp];
}

// The box around the cylinders of the actor that collide, with the actor at `place`.
static bool colliding_cylinders(World& w, Object* actor, Vec3 place, Vec3& low, Vec3& high) {
    bool any = false;
    const auto grow = [&](Object* part) {
        if (!is_cylinder(part) || !w.get_bool(part, "CollideActors")) return;
        const auto at = vadd(place, w.get_vec(part, "Translation"));
        const float r = w.get_float(part, "CollisionRadius"), h = w.get_float(part, "CollisionHeight");
        const Vec3 a{at.x - r, at.y - r, at.z - h}, b{at.x + r, at.y + r, at.z + h};
        low = any ? Vec3{std::min(low.x, a.x), std::min(low.y, a.y), std::min(low.z, a.z)} : a;
        high = any ? Vec3{std::max(high.x, b.x), std::max(high.y, b.y), std::max(high.z, b.z)} : b;
        any = true;
    };
    if (const auto* p = w.prop_of(actor, "Components"); p && p->pk == PropKind::Array) {
        const auto& parts = *reinterpret_cast<const ScriptArray*>(actor->props + p->offset);
        for (int32_t i = 0; i < parts.num; ++i) grow(static_cast<Object**>(parts.data)[i]);
    }
    return any;
}

BoundingCylinder actor_bounding_cylinder(World& w, Object* actor) {
    Vec3 low, high;
    if (!colliding_cylinders(w, actor, {}, low, high)) {
        const auto e = actor_shape(w, actor).half_extent;
        low = {-e.x, -e.y, -e.z}, high = e;
    }
    const float x = (high.x - low.x) * .5f, y = (high.y - low.y) * .5f;
    return {float(std::sqrt(double(y) * y + double(x) * x)), (high.z - low.z) * .5f};
}

// AActor::IsOverlapping (PC 0x00b93a80): when the primary component of the other actor is no cylinder, all its
// components are asked. A weapon on the ground touches so: its primary component is the mesh, which has no simple
// shape. `flags` false finds a cylinder that is switched off too.
static Object* secondary_cylinder(World& w, Object* actor, bool flags) {
    if (w.linker().profile() != GameProfile::MirrorsEdge || !actor || !actor->props || !actor->cls) return nullptr;
    const auto& cls = collision_class(actor->cls);
    const auto* primary = object_prop(actor, cls.fields[CollisionComponent]);
    if (!primary || !primary->cls) return nullptr;
    const auto& kind = collision_class(primary->cls);
    if (kind.types[CylinderComp] || kind.types[BoxComp] || kind.types[BrushComp] || kind.types[StaticMesh]) return nullptr;
    const auto* p = cls.fields[ActorComponents];
    if (!p || p->pk != PropKind::Array) return nullptr;
    const auto& list = *reinterpret_cast<const ScriptArray*>(actor->props + p->offset);
    for (int32_t i = 0; list.data && i < list.num; ++i) {
        auto* component = static_cast<Object* const*>(list.data)[i];
        if (class_contains(component, CylinderComp) &&
            (!flags || (trace_flag(component, ComponentCollides) && trace_flag(component, BlockNonZeroExtent))))
            return component;
    }
    return nullptr;
}

static ActorShape touch_shape(World& w, Object* actor) {
    auto s = actor_shape(w, actor);
    if (s.valid()) return s;
    if (auto* component = secondary_cylinder(w, actor, true)) {
        const float r = float_prop(component, own_prop(component, CollisionRadius), 0.f);
        const float h = float_prop(component, own_prop(component, CollisionHeight), 0.f);
        if (r > 0.01f && h > 0.01f) {
            s.kind = ActorShape::Kind::Cylinder;
            s.component = component;
            s.half_extent = {r, r, h};
        }
    }
    return s;
}

bool shapes_overlap(const ActorShape& a, const ActorShape& b) {
    if (!a.valid() || !b.valid()) return false;
    return std::fabs(a.location.x - b.location.x) <= a.half_extent.x + b.half_extent.x &&
           std::fabs(a.location.y - b.location.y) <= a.half_extent.y + b.half_extent.y &&
           std::fabs(a.location.z - b.location.z) <= a.half_extent.z + b.half_extent.z;
}

// AActor::IsOverlapping (00B93A80) and UCylinderComponent::PointCheck (00D33260).
bool bodies_touch(World& w, const ActorShape& a, const ActorShape& b) {
    constexpr auto round = ActorShape::Kind::Cylinder;
    if (a.kind != round || b.kind != round || box_touch || w.linker().profile() != GameProfile::MirrorsEdge)
        return shapes_overlap(a, b);
    const float x = a.location.x - b.location.x, y = a.location.y - b.location.y;
    const float z = a.location.z - b.location.z;
    const float radius = a.half_extent.x + b.half_extent.x, height = a.half_extent.z + b.half_extent.z;
    return z * z < height * height && x * x + y * y < radius * radius;
}

void actor_collision_release_world(const World& world) {
    g_body_sets.clear();
    const uint32_t id = world.generation();
    bool dropped = false;
    for (auto it = g_touching.begin(); it != g_touching.end(); ) {
        if (it->first.first != id) { ++it; continue; }
        Object* pawn = it->first.second;
        for (Object* other : it->second) {
            touching_remove(pawn, other);
            touching_remove(other, pawn);
        }
        it = g_touching.erase(it);
        dropped = true;
    }
    for (auto it = g_volumes.begin(); it != g_volumes.end(); ) {
        if (it->first.first != id) { ++it; continue; }
        Object* pawn = it->first.second;
        for (const auto& [vol, paired] : it->second) {
            if (!paired) continue;
            touching_remove(pawn, vol);
            touching_remove(vol, pawn);
        }
        it = g_volumes.erase(it);
        dropped = true;
    }
    for (auto it = g_volume_shapes.begin(); it != g_volume_shapes.end(); ) {
        if (it->second.world == id) {
            it = g_volume_shapes.erase(it);
            ++g_volume_shape_generation;
            dropped = true;
        } else ++it;
    }
    if (dropped) ++g_touch_epoch;
}

void actor_collision_reset() {
    ++g_touch_epoch;
    for (const auto& [key, others] : g_touching) {
        Object* pawn = key.second;
        for (Object* other : others) {
            touching_remove(pawn, other);
            touching_remove(other, pawn);
        }
    }
    for (const auto& [key, inside] : g_volumes) {
        Object* pawn = key.second;
        for (const auto& [vol, paired] : inside) {
            if (!paired) continue;
            touching_remove(pawn, vol);
            touching_remove(vol, pawn);
        }
    }
    clear_collision_classes();
    g_touching.clear();
    g_volumes.clear();
    g_volume_shapes.clear();
    g_body_sets.clear();
    ++g_volume_shape_generation;
    g_volume_class = nullptr;
    g_physics_volume_class = nullptr;
    g_trigger_volume_class = nullptr;
    g_checkpoint_volume_class = nullptr;
}

void actor_collision_bind(Linker& linker) {
    ++g_touch_epoch;
    g_volume_class = linker.find_class("Engine.Volume");
    g_physics_volume_class = linker.find_class("Engine.PhysicsVolume");
    g_trigger_volume_class = linker.find_class("Engine.TriggerVolume");
    g_checkpoint_volume_class = linker.profile() == GameProfile::MirrorsEdge
        ? linker.find_class("TdGame.TdCheckpointVolume") : nullptr;
    g_box_against_hull = linker.profile() == GameProfile::MirrorsEdge;
}

namespace {

// The box around both, for the broad phase. The margin covers the rounding.
ActorShape united_shape(ActorShape a, const ActorShape& b) {
    const Vec3 low{std::min(a.location.x - a.half_extent.x, b.location.x - b.half_extent.x),
                   std::min(a.location.y - a.half_extent.y, b.location.y - b.half_extent.y),
                   std::min(a.location.z - a.half_extent.z, b.location.z - b.half_extent.z)};
    const Vec3 high{std::max(a.location.x + a.half_extent.x, b.location.x + b.half_extent.x),
                    std::max(a.location.y + a.half_extent.y, b.location.y + b.half_extent.y),
                    std::max(a.location.z + a.half_extent.z, b.location.z + b.half_extent.z)};
    a.location = vmul(vadd(low, high), .5f);
    a.half_extent = vadd(vmul(vsub(high, low), .5f), {.125f, .125f, .125f});
    return a;
}

ActorShape move_shape(ActorShape body, const PawnMove& move) {
    body.location = move.from;
    body.half_extent = {move.radius, move.radius, move.half_height};
    return body;
}

ActorShape swept_shape(const ActorShape& body, Vec3 delta) {
    ActorShape end = body;
    end.location = vadd(body.location, delta);
    return united_shape(body, end);
}

// Keep the live actor-list cursor across callbacks, with the original pass
// length as the limit. Recollect the suffix after any callback so earlier
// events can move, spawn, destroy, or change the collision of later actors.
// next() needs an index; the full scan in tick_actor_collision follows the
// same cursor rules without it.
class CollisionPass {
public:
    CollisionPass(World& world, Object* pawn, const ActorShape& shape, bool volumes,
                  const std::set<Object*>& touching, TouchBroadphase* index)
        : world_(world), pawn_(pawn), shape_(shape), reach_(shape), volumes_(volumes), touching_(touching),
          index_(index), limit_(world.actors().size()) {}

    bool next(size_t& slot) {
        const size_t end = std::min(limit_, world_.actors().size());
        if (next_ >= end) return false;
        if (refresh_) {
            if (volumes_) shape_ = united_shape(actor_shape(world_, pawn_), reach_);
            indexed_ = index_->collect(world_, shape_, volumes_, touching_, candidates_, next_ != 0);
            candidate_ = indexed_ ? size_t(std::lower_bound(candidates_.begin(), candidates_.end(),
                                                            uint32_t(next_)) -
                                           candidates_.begin()) : 0;
            refresh_ = false;
            if (index_->mode == TouchBroadphaseMode::Check) check(end);
        }
        if (indexed_ && (candidate_ == candidates_.size() || candidates_[candidate_] >= end))
            return false;
        slot = indexed_ ? candidates_[candidate_++] : next_;
        next_ = slot + 1;
        return true;
    }

    void after_callbacks() { refresh_ = true; }

private:
    // Compare the ordered accepted actors and in-pass separations before any
    // callbacks run. The uncached volume probe leaves the legacy lazy cache
    // alone. Subsequent comparisons see the results of actual callbacks.
    void check(size_t end) {
        ++index_->checks;
        if (!indexed_) return;
        if (!index_->list_matches(world_)) {
            std::fprintf(stderr, "touch_broadphase list mismatch at frame %d\n", world_.frame());
            std::abort();
        }
        const auto accepted = [&](size_t slot) {
            Object* other = world_.actors()[slot];
            if (volumes_) {
                if (!eligible_volume(world_, pawn_, other)) return false;
                const auto cached = g_volume_shapes.find(other);
                const ActorShape shape = cached == g_volume_shapes.end() ?
                    actor_shape(world_, other) : cached->second.shape;
                return shapes_overlap(shape, shape_);
            }
            if (!eligible_touch(world_, pawn_, other)) return false;
            const ActorShape shape = touch_shape(world_, other);
            return shape.valid() && (bodies_touch(world_, shape_, shape) || touching_.count(other));
        };
        size_t candidate = candidate_;
        for (size_t slot = next_; slot < end; ++slot) {
            if (!accepted(slot)) continue;
            while (candidate < candidates_.size() && candidates_[candidate] < end &&
                   !accepted(candidates_[candidate]))
                ++candidate;
            if (candidate == candidates_.size() || candidates_[candidate] != slot) mismatch(slot);
            ++candidate;
        }
        for (; candidate < candidates_.size() && candidates_[candidate] < end; ++candidate)
            if (accepted(candidates_[candidate])) mismatch(candidates_[candidate]);
    }

    [[noreturn]] void mismatch(size_t slot) const {
        std::fprintf(stderr, "touch_broadphase mismatch at frame %d in %s, slot %llu (%s), pawn %s\n",
                     world_.frame(), volumes_ ? "volumes" : "touch",
                     static_cast<unsigned long long>(slot),
                     world_.actors()[slot]->path().c_str(), pawn_->path().c_str());
        std::abort();
    }

    World& world_;
    Object* pawn_;
    ActorShape shape_, reach_;
    bool volumes_;
    const std::set<Object*>& touching_;
    TouchBroadphase* index_;
    size_t limit_, next_ = 0, candidate_ = 0;
    bool refresh_ = true, indexed_ = false;
    Scratch<uint32_t> scratch_;
    std::vector<uint32_t>& candidates_ = scratch_.get();
};

// Full scan: the live list, capped at its length when the pass started. The
// list pointer is reloaded only after callbacks, the only code in a pass that
// can spawn or destroy, so it stays in a register.
struct ScanCursor {
    explicit ScanCursor(World& world)
        : w(world), list(world.actors().data()), limit(world.actors().size()), end(limit) {}
    bool next(size_t& slot) {
        if (at >= end) return false;
        slot = at++;
        return true;
    }
    Object* actor(size_t slot) const { return list[slot]; }
    void after_callbacks() {
        list = w.actors().data();
        end = std::min(limit, w.actors().size());
    }
    void visited_volume(size_t) {}
    World& w;
    Object* const* list;
    size_t limit, end, at = 0;
};

// Indexed pass: the same cursor rules over the broad-phase candidates.
struct IndexCursor {
    IndexCursor(World& world, Object* pawn, const ActorShape& shape, bool volumes,
                const std::set<Object*>& touching, TouchBroadphase* broadphase)
        : w(world), index(broadphase), pass(world, pawn, shape, volumes, touching, broadphase) {}
    bool next(size_t& slot) { return pass.next(slot); }
    Object* actor(size_t slot) const { return w.actors()[slot]; }
    void after_callbacks() { pass.after_callbacks(); }
    void visited_volume(size_t slot) { index->learn_volume(w, slot); }
    World& w;
    TouchBroadphase* index;
    CollisionPass pass;
};

// Where along the moves of the tick `body` first touches `other`: the number of the move and the share of it.
float touch_time(const ActorShape& body, const std::vector<PawnMove>& moves, const ActorShape& other) {
    for (size_t i = 0; i < moves.size(); ++i) {
        const auto& move = moves[i];
        const Vec3 at = vsub(move.from, other.location), step = vmul(move.delta, move.time);
        const float radius = move.radius + other.half_extent.x, height = move.half_height + other.half_extent.z;
        float enter = 0.f, leave = 1.f;
        const auto slab = [&](float from, float delta, float reach) {
            if (delta == 0.f) {
                if (!(std::fabs(from) < reach)) leave = -1.f;
                return;
            }
            const float a = (-reach - from) / delta, b = (reach - from) / delta;
            enter = std::max(enter, std::min(a, b));
            leave = std::min(leave, std::max(a, b));
        };
        slab(at.z, step.z, height);
        const float a = step.x * step.x + step.y * step.y, b = at.x * step.x + at.y * step.y;
        const float c = at.x * at.x + at.y * at.y - radius * radius;
        if (other.kind != ActorShape::Kind::Cylinder) {
            slab(at.x, step.x, radius);
            slab(at.y, step.y, move.radius + other.half_extent.y);
        } else if (a == 0.f) {
            if (!(c < 0.f)) continue;
        } else {
            const float root = b * b - a * c;
            if (!(root > 0.f)) continue;
            enter = std::max(enter, (-b - detmath::sqrt(root)) / a);
            leave = std::min(leave, (-b + detmath::sqrt(root)) / a);
        }
        if (enter <= leave) return float(i) + enter;
    }
    return float(moves.size());
}

// 1. Touch pairs: every non-volume collision actor that can take part.
template<class Cursor>
void touch_pairs(World& w, Object* pawn, const ActorShape& ps, std::set<Object*>& touching,
                 std::vector<Object*>& seen, Cursor cursor) {
    // PC MoveActor 00C12050 sorts the contacts of a move by time and touches them in that order. Then 00B96660
    // ends the pairs that no longer overlap.
    const bool by_time = w.linker().profile() == GameProfile::MirrorsEdge && !box_touch;
    Scratch<std::pair<float, Object*>> fresh_buffer;
    Scratch<Object*> gone_buffer;
    auto& fresh = fresh_buffer.get();
    auto& gone = gone_buffer.get();
    size_t slot = 0;
    while (cursor.next(slot)) {
        Object* other = cursor.actor(slot);
        // eligible_touch, spelled out so the full scan keeps it inline.
        if (!other || other == pawn || !other->props || !other->cls || !w.is_live(other)) continue;
        if (is_volume(other)) continue;
        const auto& cls = collision_class(other->cls);
        if (cls.types[StreamingVolume] || !bool_prop(other, cls.fields[CollideActors]) ||
            in_world_geometry(other, cls)) continue;
        const ActorShape os = touch_shape(w, other);
        if (!os.valid()) continue;
        seen.push_back(other);
        // PC 0x00b93a80: an actor and what it stands on, or is carried by, never touch.
        const bool overlap = bodies_touch(w, ps, os) && !(by_time && (is_based_on(pawn, other) || is_based_on(other, pawn)));
        if (by_time) {
            if (overlap != (touching.count(other) != 0)) {
                if (!overlap) gone.push_back(other);
                // The sweep that starts a pair asks the flags of the component, the test that ends it does not. And 00C12050 leaves
                // out a contact whose body blocks the mover (00B91DB0): he gets the bump of the move.
                else if (trace_flag(os.component, ComponentCollides) && trace_flag(os.component, BlockNonZeroExtent) &&
                         !blocks_source(pawn, other, os.component))
                    fresh.push_back({touch_time(ps, pawn_movement_info(pawn).moves, os), other});
            }
            continue;
        }
        if (overlap && !touching.count(other)) {
            touch_begin(w, pawn, other, ps, os);
        } else if (!overlap && touching.count(other)) {
            touch_end(w, pawn, other, ps, os);
        } else {
            continue;
        }
        cursor.after_callbacks();
    }
    // The actor scan leaves meshes to the level. A pawn can enter a non-blocking mesh while the mover
    // stands still, so CheckEncroachment on the mover cannot start this pair. Only check registered
    // touch sources. The box orders contacts, the cooked body decides whether they really touch.
    auto* events = w.kismet();
    auto* geometry = collision_world();
    if (by_time && events && geometry && !events->touch_movers().empty() && bool_prop(pawn, CollideActors)) {
        for (auto* other : events->touch_movers()) {
            if (!w.is_live(other) || !bool_prop(other, CollideActors) || touching.count(other) ||
                is_based_on(pawn, other) || is_based_on(other, pawn)) continue;
            auto* component = object_prop(other, CollisionComponent);
            if (!component || !class_contains(component, StaticMesh) || !trace_flag(component, ComponentCollides) ||
                !trace_flag(component, BlockNonZeroExtent) || blocks_source(pawn, other, component)) continue;
            Vec3 lo, hi;
            if (!geometry->component_box(component, &lo, &hi)) continue;
            ActorShape box{ActorShape::Kind::Box, vmul(vadd(lo, hi), .5f), vmul(vsub(hi, lo), .5f), component};
            if (shapes_overlap(ps, box) && geometry->overlaps_component(component, ps.location, ps.half_extent)) {
                seen.push_back(other);
                fresh.push_back({touch_time(ps, pawn_movement_info(pawn).moves, box), other});
            }
        }
    }
    if (fresh.empty() && gone.empty()) return;
    std::stable_sort(fresh.begin(), fresh.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    // A callback can remove either actor or end the pair.
    const auto still = [&](Object* other, bool paired) {
        return w.is_live(pawn) && w.is_live(other) && (touching.count(other) != 0) == paired;
    };
    for (const auto& [time, other] : fresh)
        if (still(other, false) && bool_prop(other, CollideActors))
            touch_begin(w, pawn, other, ps, touch_shape(w, other));
    for (auto* other : gone)
        if (still(other, true)) touch_end(w, pawn, other, ps, touch_shape(w, other));
}

bool resolves_pawn_zone(World& w, Object* pawn) {
    return w.linker().profile() == GameProfile::MirrorsEdge && class_contains(pawn, Pawn);
}
void resolve_pawn_zone(World& w, Object* pawn, const std::vector<Object*>& candidates);

// Called after the bounds test. Only a new pair needs the contact plane.
bool volume_narrow_phase(World& w, Object* volume, const ActorShape& vs, const ActorShape& as,
                         bool contact, Vec3* normal = nullptr) {
    if (contact) {
        if (normal) *normal = contact_normal(vs, as);
        return brush_hull_overlap(volume, as, true, nullptr, nullptr, normal);
    }
    // ME checkpoints are Volumes, not TriggerVolumes. Some enclosing boxes
    // reach back into the previous challenge. An early Touch there consumes
    // the entry before the checkpoint's listener has been activated.
    const bool checkpoint = has_class(volume, g_checkpoint_volume_class);
    if (!checkpoint && (w.chapter_arrival() < 0 || !has_class(volume, g_trigger_volume_class)))
        return true;
    return brush_hull_overlap(volume, as, true);
}

// PC MoveActor 00C12E66..00C12EE4 touches every contact of the sweep that comes
// before the blocking one, then 00B96660 ends the pairs that no longer overlap.
bool move_crosses_volume(Object* volume, const ActorShape& bounds, const ActorShape& pawn,
                         const std::vector<PawnMove>& moves, Vec3* normal) {
    for (const auto& move : moves) {
        const auto body = move_shape(pawn, move);
        if (!shapes_overlap(bounds, swept_shape(body, move.delta))) continue;
        SweepHit hit;
        hit.time = 1.f;
        // A miss keeps time 1. A move that starts inside is a pair of the pass before.
        if (!brush_hull_overlap(volume, body, false, &move.delta, &hit.time, normal) || !(hit.time > 0.f) ||
            !(hit.time < 1.f)) continue;
        hit.source = CollisionSource::Convex;
        me_trace::component_contact(hit, move.from, vadd(move.from, move.delta), body.half_extent);
        if (hit.time < move.time) return true;
    }
    return false;
}

// 2. Volumes the pawn is inside: ActorEnteredVolume and PhysicsVolume.
template<class Cursor>
void volume_pass(World& w, Object* pawn, VolumeSet& inside, const std::vector<PawnMove>& moves,
                 std::vector<Object*>& now, Cursor cursor) {
    size_t slot = 0;
    ActorShape shape;
    bool refresh = true;
    while (cursor.next(slot)) {
        Object* vol = cursor.actor(slot);
        // eligible_volume, spelled out like the touch pass.
        if (!vol || vol == pawn || !vol->props || !vol->cls || !w.is_live(vol)) continue;
        if (!is_volume(vol) || is_level_streaming_volume(vol)) continue;
        const auto bounds = cached_volume_shape(w, vol);
        if (refresh) {
            shape = actor_shape(w, pawn);
            refresh = false;
        }
        cursor.visited_volume(slot);
        const auto crossed = [&] {
            Vec3 face{};
            if (moves.empty() || inside.count(vol) || !volume_contact(pawn, vol) ||
                !move_crosses_volume(vol, bounds, shape, moves, &face)) return;
            volume_begin(w, pawn, vol, face);
            if (w.is_live(vol) && w.is_live(pawn)) volume_end(w, pawn, vol);
            refresh = true;
            cursor.after_callbacks();
        };
        if (!shapes_overlap(bounds, shape)) {
            crossed();
            continue;
        }
        const auto it = inside.find(vol);
        const bool held = it != inside.end();
        const bool paired = held && it->second;
        const bool contact = volume_contact(pawn, vol);
        Vec3 normal{};
        if (!volume_narrow_phase(w, vol, bounds, shape, contact, held && !paired ? &normal : nullptr)) {
            crossed();
            continue;
        }
        now.push_back(vol);
        if (held && paired == contact) continue;
        if (!held) {
            inside.emplace(vol, false);
            w.event_parms(vol, "ActorEnteredVolume", [&](Function* fn, uint8_t* p) {
                fill_object(fn, p, "Other", pawn);
            });
            if (has_class(vol, g_physics_volume_class) && !resolves_pawn_zone(w, pawn)) {
                w.set_object(pawn, "PhysicsVolume", vol);
                w.event_parms(pawn, "PhysicsVolumeChange", [&](Function* fn, uint8_t* p) {
                    fill_object(fn, p, "NewVolume", vol);
                });
            }
        }
        if (held) {
            if (contact) volume_begin(w, pawn, vol, normal);
            else volume_end(w, pawn, vol, false);
        } else if (w.is_live(vol) && w.is_live(pawn) && inside.count(vol) && volume_contact(pawn, vol)) {
            // ActorEnteredVolume may enable contact or move the pawn.
            const auto body = actor_shape(w, pawn);
            const auto current = cached_volume_shape(w, vol);
            if (shapes_overlap(current, body) &&
                volume_narrow_phase(w, vol, current, body, true, &normal))
                volume_begin(w, pawn, vol, normal);
        }
        // A callback can change the pawn's component, location or size.
        refresh = true;
        cursor.after_callbacks();
    }
}

}  // namespace

PawnContacts actor_contacts(World& w, Object* pawn) {
    PawnContacts out;
    if (!pawn) return out;
    if (auto it = g_touching.find({w.generation(), pawn}); it != g_touching.end())
        for (auto* object : it->second)
            if (w.is_live(object)) out.touching.push_back(object);
    if (auto it = g_volumes.find({w.generation(), pawn}); it != g_volumes.end())
        for (const auto& entry : it->second)
            if (w.is_live(entry.first)) out.volumes.push_back(entry.first);
    const auto less = [&](Object* a, Object* b) { return w.vm().object_order(a) < w.vm().object_order(b); };
    std::sort(out.touching.begin(), out.touching.end(), less);
    std::sort(out.volumes.begin(), out.volumes.end(), less);
    out.physics_volume = w.get_object(pawn, "PhysicsVolume");
    return out;
}

void restore_actor_contacts(World& w, Object* pawn, const PawnContacts& saved) {
    if (!pawn || !w.is_live(pawn)) return;
    // Startup can leave reflected contacts that did not come from our
    // collision pass. Remove both directions before installing the snapshot.
    const auto old = actor_contacts(w, pawn);
    for (auto* other : old.touching) touching_remove(other, pawn);
    for (auto* other : old.volumes) touching_remove(other, pawn);
    for (auto* other : w.actors()) if (other != pawn) touching_remove(other, pawn);
    if (auto* property = own_prop(pawn, Touching);
        property && property->pk == PropKind::Array) {
        auto& current = *reinterpret_cast<ScriptArray*>(pawn->props + property->offset);
        array_free(current);
    }
    const auto live_actor = [&](Object* object) {
        return object && object->is_a(w.actor_class()) && w.is_live(object);
    };
    auto& touching = tracked_touching(w, pawn);
    auto& volumes = tracked_volumes(w, pawn);
    touching.clear();
    volumes.clear();
    for (auto* other : saved.touching) if (other != pawn && live_actor(other)) {
        touching.insert(other);
        touching_add(pawn, other);
        touching_add(other, pawn);
    }
    for (auto* vol : saved.volumes) if (vol != pawn && live_actor(vol) && is_volume(vol)) {
        const bool pair = volume_contact(pawn, vol) && volume_encompasses(w, vol, pawn);
        volumes.emplace(vol, pair);
        if (pair) {
            touching_add(pawn, vol);
            touching_add(vol, pawn);
        }
    }
    auto* pv = saved.physics_volume;
    w.set_object(pawn, "PhysicsVolume",
                 live_actor(pv) && g_physics_volume_class && pv->is_a(g_physics_volume_class) ? pv : nullptr);
}

// A pair of mover_touches_pawn that holds. The actor pass leaves the meshes of the level to the collision world.
static bool in_mover_mesh(World& w, const ActorShape& body, Object* other) {
    auto* world = collision_world();
    if (!world || !w.is_live(other) || !bool_prop(other, CollideActors)) return false;
    auto* component = object_prop(other, CollisionComponent);
    return component && class_contains(component, StaticMesh) &&
           world->overlaps_component(component, body.location, body.half_extent);
}

void mover_touches_pawn(World& w, Object* mover, Object* pawn) {
    if (!tracked_touching(w, pawn).insert(mover).second) return;
    // The end of 0x00c12f50: without a normal of the check it is the way from the pawn to the place of the mover.
    const Vec3 way = vsub(w.get_vec(mover, "Location"), w.get_vec(pawn, "Location"));
    const float length = detmath::sqrt(way.x * way.x + way.y * way.y + way.z * way.z);
    begin_pair(w, mover, pawn, length > 0.f ? vmul(way, 1.f / length) : Vec3{});
}

void tick_actor_collision(World& w, Object* pawn) {
    perf::RootZone<perf::RootCollision> root;
    perf::Zone zone(perf::kActorTouch);
    if (!pawn || !pawn->props || !w.is_live(pawn)) return;

    const ActorShape ps = actor_shape(w, pawn);
    if (!ps.valid()) return;
    std::set<Object*>& touching = tracked_touching(w, pawn);

    // The membership lists are vectors: a set node per actor per tick was an
    // allocation for every actor in the level.
    auto* index = w.touch_broadphase_.get();
    Scratch<Object*> seen_buffer;
    std::vector<Object*>& seen = seen_buffer.get();
    auto in_list = [](const std::vector<Object*>& v, const Object* o) {
        return std::find(v.begin(), v.end(), o) != v.end();
    };
    // Level meshes are not in the synthetic shape scan. A swept floor
    // contact against a colliding, non-static mesh is still a real touch
    // (e.g. a movable platform). Keep it until the supporting contact ends.
    if (auto* base = object_prop(pawn, Base); w.is_live(base) && pawn_movement_info(pawn).on_floor) {
        auto* component = object_prop(base, CollisionComponent);
        if (component && class_contains(component, StaticMesh) && !w.get_bool(base, "bStatic") &&
            !bool_prop(base, WorldGeometry) && bool_prop(base, CollideActors)) {
            seen.push_back(base);
            if (!touching.count(base)) {
                ActorShape support;
                support.location = {ps.location.x, ps.location.y, ps.location.z - ps.half_extent.z};
                support.component = component;
                touch_begin(w, pawn, base, ps, support);
            }
        }
    }
    if (index) touch_pairs(w, pawn, ps, touching, seen, IndexCursor(w, pawn, ps, false, touching, index));
    else touch_pairs(w, pawn, ps, touching, seen, ScanCursor(w));
    if (mirrors_edge(w))
        for (auto* other : touching)
            if (!in_list(seen, other) && in_mover_mesh(w, ps, other)) seen.push_back(other);
    // Pairs that left the actor list or stopped colliding.
    const auto less = [&](Object* a, Object* b) { return w.vm().object_order(a) < w.vm().object_order(b); };
    for (;;) {
        // UnTouch may alter either side of another pair. Select again from
        // live membership after dispatch, preserving the old recheck.
        Object* leaving = nullptr;
        for (auto* other : touching)
            if (!in_list(seen, other) && (!leaving || less(other, leaving))) leaving = other;
        if (!leaving) break;
        touch_end(w, pawn, leaving, ps, touch_shape(w, leaving));
    }

    // 2. Volumes: ActorEnteredVolume/ActorLeavingVolume and PhysicsVolume.
    auto& inside = tracked_volumes(w, pawn);
    Scratch<Object*> now_buffer;
    std::vector<Object*>& now = now_buffer.get();
    // Taken before any callback, which can move the pawn again.
    Scratch<PawnMove> moves_buffer;
    std::vector<PawnMove>& moves = moves_buffer.get();
    moves = pawn_movement_info(pawn).moves;
    clear_pawn_moves(pawn);
    ActorShape reach = ps;
    for (const auto& move : moves) reach = united_shape(reach, swept_shape(move_shape(ps, move), move.delta));
    if (index) volume_pass(w, pawn, inside, moves, now, IndexCursor(w, pawn, reach, true, touching, index));
    else volume_pass(w, pawn, inside, moves, now, ScanCursor(w));
    // UnTouch may itself refresh collision, invalidating a set iterator.
    seen.clear();
    for (const auto& entry : inside)
        if (!in_list(now, entry.first)) seen.push_back(entry.first);
    std::sort(seen.begin(), seen.end(), less);
    for (Object* vol : seen) {
        w.event_parms(vol, "ActorLeavingVolume", [&](Function* fn, uint8_t* p) {
            fill_object(fn, p, "Other", pawn);
        });
        if (has_class(vol, g_physics_volume_class) && !resolves_pawn_zone(w, pawn)) {
            w.set_object(pawn, "PhysicsVolume", nullptr);
            w.event_parms(pawn, "PhysicsVolumeChange", [&](Function* fn, uint8_t* p) {
                fill_object(fn, p, "NewVolume", nullptr);
            });
        }
        volume_end(w, pawn, vol);
    }
    // Touch and UnTouch use the actor bounds. Crossing a volume with
    // the centre can happen several frames later, without a new touch.
    if (resolves_pawn_zone(w, pawn) && w.is_live(pawn))
        resolve_pawn_zone(w, pawn, now);
}

// FKConvexElem::PointCheck (PC 0x00dd3390) and the box branch of LineCheck (0x00dd23b5) separate a box from a hull
// along the axes of the box, the faces of the hull and each edge of the hull crossed with the box axes. The caller has
// tested the faces. All in the frame of the hull: `rows` are the world axes there, `ray` the move or null.
// The least depth (0x00dd2f50, box_hull_point) or the last side entered (0x00dd1bd0) gives the normal.
struct HullContact {
    float enter = 0.f, leave = 1.f, depth = 3.4e38f;
    Vec3 normal{};
};

static bool hull_box_overlap(const apt::Value& hull, const Vec3 (&rows)[3], Vec3 extent, Vec3 at, const Vec3* ray,
                             bool want_normal, HullContact& out) {
    const auto list = [&](const char* name) {
        const auto field = hull.field(name);
        return std::pair{static_cast<const Vec3*>(field.array().data), field.array().num};
    };
    const auto dot = [](Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const auto cross = [](Vec3 a, Vec3 b) {
        return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const auto [vertices, count] = list("VertexData");
    if (!vertices || count < 1) return true;
    if (!ray && want_normal) {
        const auto [faces, faces_count] = list("FaceNormalDirections");
        const auto [edges, edges_count] = list("EdgeDirections");
        return box_hull_point({vertices, uint32_t(count), faces, uint32_t(faces_count), edges, uint32_t(edges_count)}, rows, at, extent,
                              &out.depth, &out.normal);
    }
    const auto separated = [&, vertices = vertices, count = count](Vec3 axis) {
        if (dot(axis, axis) < .0001f) return false;  // parallel edges give no axis
        float low = 3.4e38f, high = -3.4e38f;
        for (int32_t i = 0; i < count; ++i) {
            const float d = dot(vertices[i], axis);
            low = std::min(low, d);
            high = std::max(high, d);
        }
        const float radius = std::fabs(dot(rows[0], axis)) * extent.x + std::fabs(dot(rows[1], axis)) * extent.y +
                             std::fabs(dot(rows[2], axis)) * extent.z;
        const float point = dot(at, axis);
        low -= radius;
        high += radius;
        if (!ray) return point < low || point > high;
        const float speed = dot(*ray, axis);
        if (speed == 0.f) return point < low || point > high;
        const float first = ((speed > 0.f ? low : high) - point) / speed;
        const float last = ((speed > 0.f ? high : low) - point) / speed;
        if (first > out.enter) {
            out.enter = first;
            out.normal = vmul(axis, speed > 0.f ? -1.f : 1.f);
        }
        out.leave = std::min(out.leave, last);
        return out.enter > out.leave;
    };
    if (separated(cross(rows[1], rows[2])) || separated(cross(rows[2], rows[0])) ||
        separated(cross(rows[0], rows[1]))) return false;
    const auto [edges, edges_count] = list("EdgeDirections");
    for (int32_t i = 0; i < edges_count; ++i)
        for (const auto& row : rows)
            if (separated(cross(edges[i], row))) return false;
    return true;
}

// A trigger brush is a union of convex hulls. The enclosing Model box
// is only a broad phase. Test each cooked plane against the support extent
// of the body, in the brush actor's local frame. AActor::IsOverlapping
// (PC 0x00b93a80) passes the box around the cylinder of a pawn.
static bool brush_hull_overlap(const Object* volume, const ActorShape& shape, bool fallback,
                               const Vec3* ray, float* time, Vec3* normal) {
    Object* component = object_prop(volume, CollisionComponent);
    if (!component) component = live_field(volume, BrushComponent).object();
    const auto hulls = live_field(component, BrushAggGeom).field("ConvexElems");
    if (!hulls.array().num) return fallback;
    auto origin = live_field(volume, Location).as<Vec3>(PropKind::Struct);
    const auto rotation = live_field(volume, Rotation).as<Rot3>(PropKind::Struct);
    float x[3], y[3], z[3];
    rot_axes(rotation.pitch, rotation.yaw, rotation.roll, x, y, z);
    float scale = live_field(volume, DrawScale).as<float>(PropKind::Float);
    if (scale == 0.f) scale = 1.f;
    const auto axis_scale = live_field(volume, DrawScale3D).as<Vec3>(PropKind::Struct, {1, 1, 1});
    if (axis_scale.x == 0.f || axis_scale.y == 0.f || axis_scale.z == 0.f) return fallback;
    // The local hull and its broad-phase model box share the same origin.
    const auto pivot = live_field(volume, PrePivot).as<Vec3>(PropKind::Struct);
    if (pivot.x != 0.f || pivot.y != 0.f || pivot.z != 0.f) {
        const float px = pivot.x * (scale * axis_scale.x);
        const float py = pivot.y * (scale * axis_scale.y);
        const float pz = pivot.z * (scale * axis_scale.z);
        origin = vsub(origin, {px*x[0] + py*y[0] + pz*z[0],
                               px*x[1] + py*y[1] + pz*z[1],
                               px*x[2] + py*y[2] + pz*z[2]});
    }
    const Vec3 offset = vsub(shape.location, origin);
    bool valid = false;
    for (int32_t h = 0; h < hulls.array().num; ++h) {
        const auto planes = hulls.element(h).field("FacePlaneData");
        if (!planes.array().num) continue;
        valid = true;
        bool inside = true;
        float enter = 0, leave = 1;
        Vec3 entry{};
        float depth = 0.f;
        bool have_depth = false;
        Vec3 face{};
        for (int32_t i = 0; i < planes.array().num; ++i) {
            struct Plane { float w, x, y, z; };
            const auto plane = planes.element(i).as<Plane>(PropKind::Struct);
            const float a = plane.x / (scale * axis_scale.x);
            const float b = plane.y / (scale * axis_scale.y);
            const float c = plane.z / (scale * axis_scale.z);
            const Vec3 n{a * x[0] + b * y[0] + c * z[0], a * x[1] + b * y[1] + c * z[1],
                         a * x[2] + b * y[2] + c * z[2]};
            const auto extent = shape.half_extent;
            const float support = (shape.kind == ActorShape::Kind::Cylinder && !g_box_against_hull
                ? detmath::sqrt(n.x * n.x + n.y * n.y) * extent.x
                : std::fabs(n.x) * extent.x + std::fabs(n.y) * extent.y) +
                std::fabs(n.z) * extent.z;
            float distance = n.x * offset.x + n.y * offset.y + n.z * offset.z - plane.w;
            if (ray) {
                distance -= support;
                const float speed = n.x*ray->x + n.y*ray->y + n.z*ray->z;
                if (speed<0) {
                    if (-distance/speed > enter) entry = n;
                    enter = std::max(enter,-distance/speed);
                }
                else if (speed>0) leave = std::min(leave,-distance/speed);
                else if (distance>0) inside = false;
                if (enter>leave) inside = false;
                if (!inside) break;
            } else if (distance > support) {
                inside = false;
                break;
            } else if (normal) {
                // Inverse-transpose scaling changes the plane length. Compare
                // penetration in world units and return the outward unit normal.
                const float length = detmath::sqrt(n.x*n.x + n.y*n.y + n.z*n.z);
                if (length > kTiny) {
                    const float penetration = (support - distance) / length;
                    if (!have_depth || penetration < depth) {
                        have_depth = true;
                        depth = penetration;
                        face = vmul(n, 1.f / length);
                    }
                }
            }
        }
        const auto body = shape.half_extent;
        if (inside && g_box_against_hull && (body.x > 0.f || body.y > 0.f || body.z > 0.f)) {
            const Vec3 by{scale * axis_scale.x, scale * axis_scale.y, scale * axis_scale.z};
            const auto local = [&](Vec3 v) {
                return Vec3{(v.x * x[0] + v.y * x[1] + v.z * x[2]) / by.x, (v.x * y[0] + v.y * y[1] + v.z * y[2]) / by.y,
                            (v.x * z[0] + v.y * z[1] + v.z * z[2]) / by.z};
            };
            const Vec3 rows[3] = {local({1, 0, 0}), local({0, 1, 0}), local({0, 0, 1})};
            HullContact contact;
            contact.enter = enter;
            contact.leave = leave;
            const Vec3 delta = ray ? local(*ray) : Vec3{};
            inside = hull_box_overlap(hulls.element(h), rows, body, local(offset), ray ? &delta : nullptr,
                                      normal != nullptr, contact);
            if (inside && (ray ? contact.enter > enter : normal != nullptr)) {
                enter = contact.enter;
                const Vec3 n{contact.normal.x / by.x, contact.normal.y / by.y, contact.normal.z / by.z};
                entry = {n.x * x[0] + n.y * y[0] + n.z * z[0], n.x * x[1] + n.y * y[1] + n.z * z[1],
                         n.x * x[2] + n.y * y[2] + n.z * z[2]};
                const float length = detmath::sqrt(entry.x * entry.x + entry.y * entry.y + entry.z * entry.z);
                if (length > kTiny) face = vmul(entry, 1.f / length);
            }
        }
        if (inside && normal && have_depth) *normal = face;
        if (inside && time) {
            if (normal && enter < *time) {
                const float length = detmath::sqrt(entry.x*entry.x + entry.y*entry.y + entry.z*entry.z);
                *normal = length > kTiny ? vmul(entry, 1.f / length) : Vec3{};
            }
            *time = std::min(*time,enter);
        }
        else if (inside) return true;
    }
    return valid ? time!=nullptr : fallback;
}

float volume_line_time(World& w, Object* volume, Vec3 start, Vec3 end) {
    ActorShape point{};
    point.location = start;
    const auto delta = vsub(end,start);
    float time = 1.f;
    if (brush_hull_overlap(volume,point,false,&delta,&time)) return time;
    CollisionHit hit{};
    return shape_sweep(actor_shape(w,volume),start,end,{},&hit) ? hit.time : 1.f;
}

static bool contains_point(Object* volume, const ActorShape& bounds, Vec3 location) {
    ActorShape point;
    point.kind = ActorShape::Kind::Box;
    point.location = location;
    return shapes_overlap(point, bounds) && brush_hull_overlap(volume, point, true);
}

bool volume_contains_point(World& w, Object* volume, Vec3 location) {
    return contains_point(volume, cached_volume_shape(w, volume), location);
}

bool volume_encompasses(World& w, Object* volume, Object* actor) {
    const ActorShape vs = cached_volume_shape(w, volume);
    const auto body = actor_shape(w, actor);
    return shapes_overlap(vs, body) &&
           volume_narrow_phase(w, volume, vs, body, volume_contact(actor, volume));
}

namespace {

bool destination_pair(World& w, Object* actor, Object* other) {
    return other != actor && other != w.world_info() && bool_prop(other, CollideActors) &&
           w.is_live(other) && !is_based_on(other, actor) &&
           !is_level_streaming_volume(other);
}

// The answer of AActor::IsOverlapping (00B93A80), which the PC asks of each contact of a teleport: two cylinders as
// circles, a brush by its hulls, everything else by the boxes.
bool overlaps_destination(World& w, const ActorShape& moved, Object* actor, const ActorShape& other) {
    const bool point = moved.half_extent.x == 0.f && moved.half_extent.y == 0.f &&
                       moved.half_extent.z == 0.f;
    return other.valid() &&
           trace_flag(other.component, point ? BlockZeroExtent : BlockNonZeroExtent) &&
           (moved.valid() ? bodies_touch(w, moved, other)
                          : segment_box(moved.location, moved.location, other.location, other.half_extent,
                                        nullptr, nullptr)) &&
           (other.kind != ActorShape::Kind::Bounds || !moved.valid() || square_destination ||
            w.linker().profile() != GameProfile::MirrorsEdge || brush_hull_overlap(actor, moved, true));
}

// Stream candidates from the original slot snapshot. Each advance reads live
// data, including after callbacks. Never use the touch grid here: it omits
// world geometry and can hold a volume at its previous position.
bool destination_contact(World& w, Object* actor, Object* other, const ActorShape& moved,
                         bool encroach, ActorShape& candidate) {
    auto full = [&] {
        if (!destination_pair(w, actor, other) || (encroach && in_world_geometry(other))) return false;
        candidate = actor_shape(w, other);
        return overlaps_destination(w, moved, other, candidate);
    };
    if (teleport_full) return full();
    auto possible = [&] {
        if (!other || other == actor || other == w.world_info() || !other->cls) return false;
        const auto& cls = collision_class(other->cls);
        if (!bool_prop(other, cls.fields[CollideActors]) || !w.is_live(other)) return false;
        if (encroach && in_world_geometry(other, cls)) return false;
        // actor_shape can fall back to actor-level dimensions or a brush
        // even for a static mesh. With neither, only three component types
        // can supply bounds. Never discard a brush or a live volume shape.
        if (!cls.fields[CollisionRadius] && !cls.fields[CollisionHeight] && !cls.fields[Brush]) {
            auto* comp = collision_component(other, cls);
            if (!comp || !comp->cls) return false;
            const auto& c = collision_class(comp->cls);
            if (!c.types[CylinderComp] && !c.types[BoxComp] && !c.types[BrushComp]) return false;
        }
        return true;
    };
    if (!possible()) {
#if ME_HOST_CHECKS
        static const bool check = std::getenv("ME_CHECK_TELEPORT");
        if (check && full()) throw VmError{"missing teleport candidate: " + other->path()};
#endif
        return false;
    }
    if (is_based_on(other, actor) || is_level_streaming_volume(other)) return false;
    candidate = actor_shape(w, other);
    return overlaps_destination(w, moved, other, candidate);
}

// The snapshot owns actor order. After script, discard the candidate list:
// callbacks may change even a disabled actor through an untracked pointer.
// Scan the original suffix if a nested call changed the world list.
class DestinationScan {
    World& w;
    const std::vector<Object*>* actors;
    std::vector<Object*> snapshot;
    const uint64_t revision;
    std::vector<uint32_t> slots;
    size_t cursor = 0, index = 0;
    const ActorShape& moved;
    const bool encroach;
    bool indexed;

public:
    DestinationScan(World& world, const ActorShape& shape, bool check)
        : w(world), actors(&world.actors()), revision(w.actor_list_revision()), moved(shape), encroach(check),
          indexed(TouchBroadphase::destinations(w, 0, slots, moved, encroach)) {
        if (destinations_slow) before_event();
    }

    // The scan goes through the actors of its start. A function that is about to run may change the list.
    void before_event() {
        if (actors == &snapshot) return;
        snapshot = *actors;
        actors = &snapshot;
    }

    void after_event() {
        indexed = indexed && revision == w.actor_list_revision() &&
                  TouchBroadphase::destinations(w, cursor, slots, moved, encroach);
        index = 0;
    }

    bool next(Object* actor, Object*& other, ActorShape& candidate) {
        while (cursor < actors->size()) {
            if (indexed) {
                const size_t slot = index == slots.size() ? actors->size() : slots[index++];
#if ME_HOST_CHECKS
                static const bool check = std::getenv("ME_CHECK_TELEPORT");
                if (check) {
                    for (; cursor < slot; ++cursor) {
                        auto* skipped = (*actors)[cursor];
                        if (destination_pair(w, actor, skipped) && !(encroach && in_world_geometry(skipped)) &&
                            overlaps_destination(w, moved, skipped, actor_shape(w, skipped)))
                            throw VmError{"missing destination slot: " + skipped->path()};
                    }
                }
#endif
                cursor = slot;
                if (cursor == actors->size()) return false;
            }
            other = (*actors)[cursor++];
            if (destination_contact(w, actor, other, moved, encroach, candidate)) return true;
        }
        return false;
    }
};

int32_t volume_priority(World& world, Object* volume) {
    int32_t result = 0;
    if (const auto* p = world.prop_of(volume, "Priority"); p && p->pk == PropKind::Int)
        std::memcpy(&result, volume->props + p->offset, sizeof result);
    return result;
}

void volume_callback(World& world, Object* receiver, const char* event,
                     const char* parameter, Object* value) {
    world.event_parms(receiver, event, [&](Function* fn, uint8_t* parms) {
        fill_object(fn, parms, parameter, value);
    });
}

void set_body_volume(World& world, Object* actor, bool pawn, Object* body_volume) {
    Object* old_body = world.get_object(actor, "PhysicsVolume");
    Object* controller = pawn ? world.get_object(actor, "Controller") : nullptr;
    if (body_volume != old_body) {
        if (old_body) {
            // TdMovementVolume names the argument P, not Other.
            if (pawn && resolves_pawn_zone(world, actor))
                world.call_with_object(old_body, names().make("PawnLeavingVolume"), actor, "PawnLeavingVolume");
            else
                volume_callback(world, old_body, pawn ? "PawnLeavingVolume" : "ActorLeavingVolume", "Other", actor);
            volume_callback(world, actor, "PhysicsVolumeChange", "NewVolume", body_volume);
        }
        if (controller) volume_callback(world, controller, "NotifyPhysicsVolumeChange", "NewVolume", body_volume);
        world.set_object(actor, "PhysicsVolume", body_volume);
        if (pawn && resolves_pawn_zone(world, actor))
            world.call_with_object(body_volume, names().make("PawnEnteredVolume"), actor, "PawnEnteredVolume");
        else
            volume_callback(world, body_volume, pawn ? "PawnEnteredVolume" : "ActorEnteredVolume", "Other", actor);
    }
}

// MoveActor finishes touch notifications before APawn::SetZone. Select
// one body volume in actor order. Equal priority retains the first match.
// bLatent controls subsequent PawnUpdate calls, not physical membership.
template<class Inside>
Object* pick_pawn_volume(World& w, Object* pawn, Object* fallback, const std::vector<Object*>& candidates, Inside inside_volume) {
    // PC 00C11CB0: who hangs on a bone, or collides with nothing, is where his base is.
    auto* base = w.get_object(pawn, "Base");
    if ((base && w.get_object(pawn, "BaseSkelComponent")) ||
        !(w.get_bool(pawn, "bCollideWorld") || bool_prop(pawn, CollideActors))) {
        auto* his = base ? w.get_object(base, "PhysicsVolume") : nullptr;
        return his ? his : fallback;
    }
    auto* volume = fallback;
    int32_t priority = -1000000;
    for (auto* candidate : candidates) {
        if (!has_class(candidate, g_physics_volume_class) || !w.is_live(candidate) ||
            !bool_prop(candidate, CollideActors)) continue;
        const int32_t next = volume_priority(w, candidate);
        if (next <= priority) continue;
        if (inside_volume(candidate, w.get_bool(candidate, "bPhysicsOnContact"))) {
            priority = next;
            volume = candidate;
        }
    }
    return volume;
}

void resolve_pawn_zone(World& w, Object* pawn, const std::vector<Object*>& candidates) {
    auto* fallback = w.get_object(w.world_info(), "DefaultPhysicsVolume");
    set_body_volume(w, pawn, true, pick_pawn_volume(w, pawn, fallback, candidates, [&](Object* volume, bool contact) {
        return contact ? brush_hull_overlap(volume, actor_shape(w, pawn), true)
                       : volume_contains_point(w, volume, w.get_vec(pawn, "Location"));
    }));
}

}  // namespace

bool actor_birth_refused(World& world, Object* cdo, const Vec3& place) {
    if (!bool_prop(cdo, CollideActors)) return false;
    auto shape = actor_shape(world, cdo);
    shape.location = shape.valid() ? vadd(shape.location, vsub(place, world.get_vec(cdo, "Location"))) : place;
    DestinationScan scan(world, shape, true);
    Object* other;
    ActorShape candidate;
    while (scan.next(cdo, other, candidate)) {
        if (!blocks_source(cdo, other, candidate.component)) continue;
        bool veto = false;
        scan.before_event();
        world.event_parms(cdo, "EncroachingOn", [&](Function* fn, uint8_t* parms) {
            fill_object(fn, parms, "Other", other);
        }, [&](Function* fn, const uint8_t* parms) {
            if (const auto* ret = fn->return_prop) veto = bool_get(ret, parms + ret->offset);
        });
        if (veto) return true;
        scan.after_event();
    }
    return false;
}

bool actor_destination_encroached(World& world, Object* actor, const Vec3& destination) {
    perf::FrameTimer timer(&perf::FrameTimers::destination);
    if (!bool_prop(actor, CollideActors)) return false;
    const Vec3 origin = world.get_vec(actor, "Location");
    const auto rotation = world.get_rot(actor, "Rotation");
    auto shape = actor_shape(world, actor);
    shape.location = shape.valid()
        ? vadd(shape.location, vsub(destination, origin)) : destination;
    std::vector<Object*> encroached;
    DestinationScan scan(world, shape, true);
    Object* other;
    ActorShape candidate;
    while (scan.next(actor, other, candidate)) {
        if (!blocks_source(actor, other, candidate.component)) continue;
        bool veto = false;
        scan.before_event();
        world.event_parms(actor, "EncroachingOn", [&](Function* fn, uint8_t* parms) {
            fill_object(fn, parms, "Other", other);
        }, [&](Function* fn, const uint8_t* parms) {
            if (const auto* ret = fn->return_prop) veto = bool_get(ret, parms + ret->offset);
        });
        if (veto) {
            world.set_vec(actor, "Location", origin);
            world.set_rot(actor, "Rotation", rotation);
            return true;
        }
        volume_callback(world, actor, "RanInto", "Other", other);
        encroached.push_back(other);
        scan.after_event();
    }
    for (Object* other : encroached)
        if (world.is_live(other))
            volume_callback(world, other, "EncroachedBy", "Other", actor);
    return false;
}

bool actor_blocked_by(Object* source, Object* actor, Object* component) {
    return blocks_source(source, actor, component);
}

bool actor_is_based_on(Object* actor, const Object* base) {
    return is_based_on(actor, base);
}

bool retail_move_blocker(const Object* mover, Object* actor, Object* component) {
    if (!actor) return true;  // World geometry without a mapped export (e.g. BSP).
    auto* source = const_cast<Object*>(mover);
    if (actor == source || is_owned_by(actor, source) || is_owned_by(source, actor) ||
        is_based_on(actor, source)) return false;
    return (!own_prop(actor, CollideActors) || bool_prop(actor, CollideActors)) &&
           blocks_source(source, actor, component);
}

void actor_clear_collision_touches(World& world, Object* actor) {
    const auto* property = own_prop(actor, Touching);
    if (!property || !actor->props) return;
    const auto& items = *reinterpret_cast<const ScriptArray*>(actor->props + property->offset);
    const int32_t stride = prop_element_stride(prop_inner(property));
    if (stride < int32_t(sizeof(Object*))) return;
    std::vector<Object*> touching;
    for (int32_t i = 0; items.data && i < items.num; ++i) {
        Object* other = nullptr;
        std::memcpy(&other, static_cast<const uint8_t*>(items.data) + size_t(i) * stride, sizeof other);
        if (other) touching.push_back(other);
    }
    for (auto* other : touching) {
        if (!world.is_live(actor)) break;
        if (!world.is_live(other)) continue;
        bool still_touching = false;
        for (int32_t i = 0; items.data && i < items.num; ++i) {
            Object* current = nullptr;
            std::memcpy(&current, static_cast<const uint8_t*>(items.data) + size_t(i) * stride, sizeof current);
            if (current == other) { still_touching = true; break; }
        }
        if (!still_touching) continue;  // A nested UnTouch already ended this pair.
        if (is_volume(other) || is_volume(actor)) {
            // Physical membership is independent of the collision toggle.
            if (is_volume(other)) volume_end(world, actor, other, false, true);
            else volume_end(world, other, actor, false, true);
            continue;
        }
        if (auto it = g_touching.find({world.generation(), other}); it != g_touching.end())
            it->second.erase(actor);
        // End the existing pair before dispatch, so nested SetCollision cannot
        // end it again.
        touch_end(world, actor, other, actor_shape(world, actor), actor_shape(world, other));
    }
}

void actor_refresh_collision_components(Object* actor) {
    // Collision derives component transforms from the committed actor pose.
    // Discard any volume bounds previously cached at the old pose.
    if (g_volume_shapes.erase(actor)) ++g_volume_shape_generation;
}

// AActor::SetCollisionType and its component flags. Script calls it, and
// Actor.OnChangeCollision calls it for SeqAct_ChangeCollision.
bool set_collision_type(World& w, Object* self, uint8_t type) {
    enum : uint8_t {
        CustomDefault, NoCollision, BlockAll, BlockWeapons, TouchAll, TouchWeapons,
        BlockAllButWeapons, TouchAllButWeapons, BlockWeaponsKickable
    };
    w.set_byte(self, "CollisionType", type);
    w.set_byte(self, "ReplicatedCollisionType", type);
    w.set_bool(self, "bNetDirty", true);
    auto* component = w.get_object(self, "CollisionComponent");
    if (!component) return false;

    if (type == CustomDefault) {
        auto* defaults = self->cls->cdo;
        for (const char* flag : {"bCollideActors", "bBlockActors"})
            w.set_bool(self, flag, w.get_bool(defaults, flag));
        if (auto* default_component = w.get_object(defaults, "CollisionComponent"))
            for (const char* flag : {"CollideActors", "BlockActors", "BlockZeroExtent",
                                     "BlockNonZeroExtent", "BlockRigidBody"})
                w.set_bool(component, flag, w.get_bool(default_component, flag));
    } else if (type == NoCollision) {
        w.set_bool(self, "bCollideActors", false);
        w.set_bool(self, "bBlockActors", false);
        w.set_bool(component, "CollideActors", false);
        w.set_bool(component, "BlockRigidBody", false);
    } else if (type <= BlockWeaponsKickable) {
        const bool block = type == BlockAll || type == BlockWeapons ||
                           type == BlockAllButWeapons || type == BlockWeaponsKickable;
        if (!block && w.get_bool(self, "bWorldGeometry")) {
            // World geometry retains its existing block flags. Derive the
            // displayed mode from those flags instead of enabling touches.
            uint8_t current = CustomDefault;
            const bool collides = w.get_bool(self, "bCollideActors");
            if (!collides && !w.get_bool(component, "BlockRigidBody")) {
                current = NoCollision;
            } else if (collides && w.get_bool(component, "CollideActors") &&
                       (!w.get_bool(self, "bBlockActors") || w.get_bool(component, "BlockActors"))) {
                const bool zero = w.get_bool(component, "BlockZeroExtent");
                const bool extent = w.get_bool(component, "BlockNonZeroExtent");
                const bool blocks = w.get_bool(self, "bBlockActors");
                if (zero && extent) current = blocks ? BlockAll : TouchAll;
                else if (zero) {
                    current = blocks ? BlockWeapons : TouchWeapons;
                    if (blocks && w.get_bool(component, "BlockRigidBody") &&
                        w.get_byte(component, "RBChannel") == 6) current = BlockWeaponsKickable;
                } else if (extent) current = blocks ? BlockAllButWeapons : TouchAllButWeapons;
            }
            w.set_byte(self, "CollisionType", current);
        } else {
            const bool zero = type == BlockAll || type == BlockWeapons || type == TouchAll ||
                              type == TouchWeapons || type == BlockWeaponsKickable;
            const bool extent = type == BlockAll || type == TouchAll ||
                                type == BlockAllButWeapons || type == TouchAllButWeapons;
            w.set_bool(self, "bCollideActors", true);
            w.set_bool(self, "bBlockActors", block);
            w.set_bool(component, "CollideActors", true);
            w.set_bool(component, "BlockActors", block);
            w.set_bool(component, "BlockZeroExtent", zero);
            w.set_bool(component, "BlockNonZeroExtent", extent);
            w.set_bool(component, "BlockRigidBody",
                       type == BlockAll || type == BlockAllButWeapons || type == BlockWeaponsKickable);
            if (type == BlockWeaponsKickable) w.set_byte(component, "RBChannel", 6);  // RBCC_EffectPhysics
        }
    } else {
        w.set_bool(self, "bCollideActors", false);
    }
    w.set_bool(self, "BlockRigidBody", w.get_bool(component, "BlockRigidBody"));
    actor_refresh_collision_components(self);
    return true;
}

void actor_refresh_destination_touches(World& world, Object* actor) {
    perf::FrameTimer timer(&perf::FrameTimers::destination);
    auto shape = actor_shape(world, actor);
    if (!shape.valid()) shape.location = world.get_vec(actor, "Location");
    std::set<Object*> accepted;
    std::vector<Object*> old;
    if (auto* property = own_prop(actor, Touching); property && actor->props) {
        const auto& items = *reinterpret_cast<const ScriptArray*>(actor->props + property->offset);
        const int32_t stride = prop_element_stride(prop_inner(property));
        if (stride >= int32_t(sizeof(Object*))) {
            for (int32_t i = 0; i < items.num; ++i) {
                Object* other = nullptr;
                std::memcpy(&other, static_cast<const uint8_t*>(items.data) + size_t(i) * stride,
                            sizeof other);
                if (other) old.push_back(other);
            }
        }
    }
    DestinationScan scan(world, shape, false);
    Object* other;
    ActorShape candidate;
    while (world.is_live(actor) && scan.next(actor, other, candidate)) {
        if (is_volume(other) || is_volume(actor)) {
            Object* vol = is_volume(other) ? other : actor;
            Object* pawn = vol == actor ? other : actor;
            const auto& body = vol == actor ? candidate : shape;
            if (is_volume(pawn) || !volume_contact(pawn, vol, !body.valid())) continue;
            Vec3 normal{};
            if (!volume_narrow_phase(world, vol, vol == actor ? shape : candidate, body, true, &normal))
                continue;
            accepted.insert(other);
            scan.before_event();
            volume_begin(world, pawn, vol, normal);
            scan.after_event();
        } else {
            if (blocks_source(actor, other, candidate.component) ||
                (shape.valid() && !bodies_touch(world, shape, candidate))) continue;
            accepted.insert(other);
            if (std::find(old.begin(), old.end(), other) == old.end()) {
                scan.before_event();
                touch_begin(world, actor, other, shape, candidate);
                scan.after_event();
            } else tracked_touching(world, actor).insert(other);
        }
    }
    for (Object* other : old) {
        if (!world.is_live(actor)) return;
        if (accepted.count(other)) continue;
        if (is_volume(other) || is_volume(actor)) {
            Object* vol = is_volume(other) ? other : actor;
            Object* pawn = vol == actor ? other : actor;
            volume_end(world, pawn, vol, !volume_encompasses(world, vol, pawn), true);
        } else touch_end(world, actor, other, shape, actor_shape(world, other));
    }
}

void actor_refresh_destination_zone(World& world, Object* actor) {
    if (!world.is_live(actor) || !g_physics_volume_class) return;
    const bool pawn = class_contains(actor, Pawn);
    const auto location = world.get_vec(actor, "Location");
    const auto head = vadd(location, {0.f, 0.f, world.get_float(actor, "BaseEyeHeight")});
    const bool precise = pawn && resolves_pawn_zone(world, actor);
    const auto* default_class = world.linker().find_class("Engine.DefaultPhysicsVolume");
    Object* fallback = world.get_object(world.world_info(), "DefaultPhysicsVolume");
    Object* body_volume = nullptr;
    Object* head_volume = nullptr;
    ActorShape contact_shape;
    bool have_contact_shape = false;
    auto overlaps = [&](Object* volume, const ActorShape& bounds) {
        // Callbacks begin only after both volume selections have finished.
        // A new query must sample the live component again.
        if (!have_contact_shape) {
            contact_shape = actor_shape(world, actor);
            have_contact_shape = true;
        }
        return shapes_overlap(contact_shape, bounds) &&
               (!precise || brush_hull_overlap(volume, contact_shape, true));
    };
    size_t cursor = 0;
    while (auto* volume = world.next_actor_of_class(g_physics_volume_class, &cursor)) {
        if (!world.is_live(volume)) continue;
        if (volume->is_a(default_class)) {
            fallback = volume;
            continue;
        }
        if (precise && !bool_prop(volume, CollideActors)) continue;
        ActorShape bounds;
        if (!precise || !TouchBroadphase::has_captured_brush(world, volume)) {
            bounds = actor_shape(world, volume);
            if (!bounds.valid()) continue;
        }
        // No callback between the body and head probes. Keep the legacy
        // cached shape separate from the live contact bounds above.
        const auto point_bounds = precise ? cached_volume_shape(world, volume) : bounds;
        const auto inside = [&](const Vec3& point) {
            if (precise) return contains_point(volume, point_bounds, point);
            return segment_box(point, point, bounds.location, bounds.half_extent, nullptr, nullptr);
        };
        const auto contact = [&] {
            if (!world.get_bool(volume, "bPhysicsOnContact")) return false;
            if (!bounds.valid()) bounds = actor_shape(world, volume);
            return overlaps(volume, bounds);
        };
        if ((inside(location) || contact()) &&
            (!body_volume || volume_priority(world, volume) > volume_priority(world, body_volume)))
            body_volume = volume;
        if (pawn && inside(head) &&
            (!head_volume || volume_priority(world, volume) > volume_priority(world, head_volume)))
            head_volume = volume;
    }
    if (!body_volume) body_volume = fallback;
    if (!head_volume) head_volume = fallback;
    Object* controller = pawn ? world.get_object(actor, "Controller") : nullptr;
    set_body_volume(world, actor, pawn, body_volume);
    if (pawn && head_volume != world.get_object(actor, "HeadVolume")) {
        bool handled = false;
        world.event_parms(controller, "NotifyHeadVolumeChange", [&](Function* fn, uint8_t* parms) {
            fill_object(fn, parms, "NewVolume", head_volume);
        }, [&](Function* fn, const uint8_t* parms) {
            if (const auto* ret = fn->return_prop) handled = bool_get(ret, parms + ret->offset);
        });
        if (!handled) volume_callback(world, actor, "HeadVolumeChange", "NewHeadVolume", head_volume);
        world.set_object(actor, "HeadVolume", head_volume);
    }
}

// AActor::PreBeginPlay (00C10830) calls SetZone (00C13C20) after its event.
void actor_spawn_zone(World& world, Object* actor) {
    if (class_contains(actor, Pawn) && resolves_pawn_zone(world, actor)) actor_refresh_destination_zone(world, actor);
}

std::vector<Object*> overlapping_actors(World& w, Object* self, Class* base, float radius,
                                        const Vec3* loc, bool ignore_hidden) {
    std::vector<Object*> out;
    if (!self || !self->props || !self->cls) return out;
    const ActorShape ss = actor_shape(w, self);
    const bool mirrors_edge = w.linker().profile() == GameProfile::MirrorsEdge;
    const Vec3 center = loc ? *loc : w.get_vec(self, "Location");
    for (Object* other : w.actors()) {
        if (!other || other == self || !other->props || !other->cls || !w.is_live(other)) continue;
        if (base && !other->is_a(base)) continue;
        if (!bool_prop(other, CollideActors)) continue;
        if (ignore_hidden && bool_prop(other, Hidden)) continue;
        if (in_world_geometry(other)) continue;
        const ActorShape os = actor_shape(w, other);
        if (!os.valid() || (mirrors_edge && !trace_flag(os.component, ComponentCollides))) continue;
        const bool overlap =
            radius > 0.f
                ? (std::fabs(os.location.x - center.x) <= radius + os.half_extent.x &&
                   std::fabs(os.location.y - center.y) <= radius + os.half_extent.y &&
                   std::fabs(os.location.z - center.z) <= radius + os.half_extent.z)
                : (ss.valid() && shapes_overlap(ss, os));
        if (overlap) out.push_back(other);
    }
    return out;
}

std::vector<RadialHit> radial_hits(World& w, Object* centre, float radius, float amount, float momentum, bool falloff) {
    std::vector<RadialHit> hits;
    const Vec3 from = w.get_vec(centre, "Location");
    for (Object* actor : radius > 0.f ? overlapping_actors(w, centre, nullptr, radius, &from, false) : std::vector<Object*>{}) {
        // 0x0102c540: the sphere reaches the box of the component.
        const ActorShape shape = actor_shape(w, actor);
        const auto outside = [](float at, float middle, float half) {
            const float low = middle - half, high = middle + half;
            return at < low ? at - low : at > high ? at - high : 0.f;
        };
        const Vec3 gap{outside(from.x, shape.location.x, shape.half_extent.x), outside(from.y, shape.location.y, shape.half_extent.y),
                       outside(from.z, shape.location.z, shape.half_extent.z)};
        if (!(radius * radius >= gap.x * gap.x + gap.y * gap.y + gap.z * gap.z)) continue;
        // Then the origin of the actor counts, not its box.
        const Vec3 to = w.get_vec(actor, "Location"), d{to.x - from.x, to.y - from.y, to.z - from.z};
        const double exact = std::sqrt(double(d.x * d.x + d.y * d.y + d.z * d.z));
        if (double(radius) < exact) continue;
        const float distance = float(exact), one = 1.f / distance;
        int32_t damage = int32_t(amount);
        // The factor is cut to a whole number too: with falloff only an actor at the very centre is hurt.
        if (falloff) damage *= int32_t(1.f - distance / radius);
        hits.push_back({actor, damage, {momentum * (one * d.x), momentum * (one * d.y), momentum * (one * d.z)}});
    }
    return hits;
}

bool colliding_actor_in_sight(World& w, Object* self, Object* actor, const Class* base, Vec3 from, bool ignore_hidden) {
    if (actor == self || !w.is_live(actor) || !bool_prop(actor, CollideActors) || (base && !actor->is_a(base)) ||
        (ignore_hidden && bool_prop(actor, Hidden))) return false;
    Vec3 low, high, middle;
    if (colliding_cylinders(w, actor, w.get_vec(actor, "Location"), low, high))
        middle = {(high.x + low.x) * .5f, (high.y + low.y) * .5f, (high.z + low.z) * .5f};
    else
        middle = actor_shape(w, actor).location;
    SweepHit hit;
    return !me_trace::world_or_mover_ray(w, self, from, middle, 0x2086, hit) || hit.actor == actor;
}

namespace {

float dot3(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }

Vec3 unit3(Vec3 v) {
    const float d = dot3(v, v);
    return d >= 1.e-8f ? vmul(v, 1.f / detmath::sqrt(d)) : Vec3{};
}

Vec3 column(const Mat4& m, int i) {
    return {m.m[4*i], m.m[4*i+1], m.m[4*i+2]};
}

bool remove_body_scale(Mat4& bone) {
    const Vec3 a = column(bone, 0), b = column(bone, 1), c = column(bone, 2);
    const Vec3 cross{a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
    if (!(std::fabs(dot3(cross, c)) > kTiny)) return false;
    for (int i = 0; i < 3; ++i) {
        const auto axis = unit3(column(bone, i));
        std::memcpy(bone.m + 4*i, &axis, sizeof axis);
    }
    return true;
}

struct RayInterval {
    float enter = 0.f, leave = 1.f;
    Vec3 normal{0, 0, 1};

    bool clip(Vec3 n, float distance, float speed) {
        if (speed == 0.f) return distance <= 0.f;
        const float t = -distance / speed;
        if (speed > 0.f) leave = std::min(leave, t);
        else if (t > enter) {
            enter = t;
            normal = n;
        }
        return enter <= leave;
    }
};

}  // namespace

// FKAggregateGeom::LineCheck (0x00dd3a30). The end is exclusive and a
// tie leaves the previous element/body in place. Rays have no pullback.
bool physics_element_line_check(const Mat4& frame, PhysicsElement kind, Vec3 size,
                                Vec3 start, Vec3 end, CollisionHit& best) {
    const Vec3 delta = vsub(end, start), offset = vsub(start, column(frame, 3));
    const float limit = best.hit ? best.time : 1.f;
    float time = limit;
    Vec3 normal{};
    if (kind == PhysicsElement::Box) {
        RayInterval range;
        range.normal = column(frame, 2);
        const float half[] = {size.x * .5f, size.y * .5f, size.z * .5f};
        for (int i = 0; i < 3; ++i) {
            const Vec3 axis = column(frame, i);
            const float p = dot3(offset, axis), v = dot3(delta, axis);
            if (!range.clip(axis, p-half[i], v) ||
                !range.clip(vmul(axis, -1), -p-half[i], -v)) return false;
        }
        time = range.enter;
        normal = range.normal;
    } else {
        const float radius = size.x;
        const float half = kind == PhysicsElement::Sphyl ? .5f * size.y : 0.f;
        const Vec3 z = column(frame, 2);
        const float height = dot3(offset, z), end_height = dot3(vsub(end, column(frame, 3)), z);
        const float length = detmath::sqrt(dot3(delta, delta));
        const Vec3 direction = length > kTiny ? vmul(delta, 1.f / length) : delta;

        // PC 0xdcee70. An initial sphere overlap has a radial normal (zero
        // at the center). Reject intersections on a cap's inner hemisphere.
        bool cap_hit = false;
        auto sphere = [&](float center) {
            const Vec3 p = vsub(offset, vmul(z, center));
            const float distance2 = dot3(p, p);
            float travel = 0.f;
            if (distance2 >= radius * radius) {
                const float along = -dot3(p, direction);
                const float perpendicular2 = distance2 - along*along;
                if (length < kTiny || along < 0.f || perpendicular2 > radius*radius) return;
                travel = along - detmath::sqrt(radius*radius - perpendicular2);
                if (travel > length) return;
            }
            const auto v = vadd(p, vmul(direction, travel));
            if (center * dot3(v, z) < 0.f) return;
            time = travel > 0.f ? travel / length : 0.f;
            normal = unit3(v);
            cap_hit = true;
        };

        // PC 0xdd1504 partitions the axis into [half,+inf), [-half,half)
        // and (-inf,-half). Check the reachable caps before the shaft.
        if (half <= 0.f) {
            sphere(0.f);
        } else {
            const float hi = std::max(height, end_height), lo = std::min(height, end_height);
            if (hi >= half) sphere(half);
            if (!cap_hit && lo < -half) sphere(-half);
            if (!cap_hit && hi >= -half && lo < half) {
                const float speed = dot3(direction, z);
                const Vec3 p = vsub(offset, vmul(z, height));
                const Vec3 d = vsub(direction, vmul(z, speed));
                const float c = dot3(p, p) - radius * radius;
                if (c <= 0.f && std::fabs(height) <= half) {
                    time = 0.f;
                    // PC 0xdd17e6 returns the local ray normal for an
                    // initial shaft overlap, even on a rotated element.
                    normal = {-dot3(direction, column(frame, 0)),
                              -dot3(direction, column(frame, 1)), -speed};
                } else {
                    const float a = dot3(d, d), b = dot3(p, d);
                    const float disc = b*b - a*c;
                    if (a <= 1.e-8f || disc < 0.f) return false;
                    const float travel = (-b - detmath::sqrt(disc)) / a;
                    if (travel <= 0.f || travel >= length || std::fabs(height + speed*travel) > half)
                        return false;
                    time = travel / length;
                    normal = unit3(vadd(p, vmul(d, travel)));
                }
            }
        }
    }
    if (!(time < limit)) return false;
    best.hit = true;
    best.time = time;
    best.location = vadd(start, vmul(delta, time));
    best.normal = normal;
    return true;
}

// FKConvexElem::LineCheck (0xdd2170). A negative entry time means
// the ray starts inside. A zero entry retains the incoming face normal.
bool physics_convex_line_check(const Mat4& frame, float scale, apt::Value planes,
                               Vec3 start, Vec3 end, CollisionHit& best) {
    const int count = planes.array().num;
    if (count <= 0) return false;
    const Vec3 delta = vsub(end, start), offset = vsub(start, column(frame, 3));
    RayInterval range;
    range.enter = -std::numeric_limits<float>::infinity();
    for (int i = 0; i < count; ++i) {
        struct Plane { float w, x, y, z; };
        const auto p = planes.element(i).as<Plane>(PropKind::Struct);
        const Vec3 n = mat4_dir(frame, {p.x, p.y, p.z});
        const float distance = dot3(n, offset) - scale*p.w, speed = dot3(n, delta);
        if (std::fabs(speed) < 1.e-8f) {
            if (distance > 0.f) return false;
            continue;
        }
        if (!range.clip(n, distance, speed) || range.leave < 0.f) return false;
    }
    if (range.enter < 0.f) {
        range.enter = 0.f;
        range.normal = vmul(unit3(delta), -1.f);
        if (dot3(range.normal, range.normal) == 0.f) range.normal = {0, 0, 1};
    }
    if (!(range.enter < (best.hit ? best.time : 1.f))) return false;
    best.hit = true;
    best.time = range.enter;
    best.location = vadd(start, vmul(delta, best.time));
    best.normal = range.normal;
    return true;
}

namespace {

bool aggregate_line_check(apt::Value geom, const Mat4& bone, float scale,
                          Vec3 start, Vec3 end, CollisionHit& best) {
    const float limit = best.hit ? best.time : 1.f;
    const auto hulls = geom.field("ConvexElems");
    for (int h = 0; h < hulls.array().num; ++h) {
        const auto planes = hulls.element(h).field("FacePlaneData");
        physics_convex_line_check(bone, scale, planes, start, end, best);
    }
    auto elements = [&](const char* key, PhysicsElement kind) {
        const auto array = geom.field(key);
        for (int i = 0; i < array.array().num; ++i) {
            const auto elem = array.element(i);
            const auto tm = elem.field("TM");
            Mat4 local;
            int k = 0;
            for (auto* plane : {"XPlane", "YPlane", "ZPlane", "WPlane"}) {
                auto v = tm.field(plane).as<Vec3>(PropKind::Struct);
                if (k == 3) v = vmul(v, scale);
                std::memcpy(local.m + 4*k++, &v, sizeof v);
            }
            auto dim = [&](const char* name) { return scale * elem.field(name).as<float>(PropKind::Float); };
            const Vec3 size = kind == PhysicsElement::Box ? Vec3{dim("X"), dim("Y"), dim("Z")}
                : Vec3{dim("Radius"), kind == PhysicsElement::Sphyl ? dim("Length") : 0.f, 0};
            physics_element_line_check(mat4_mul(bone, local), kind, size, start, end, best);
        }
    };
    elements("SphereElems", PhysicsElement::Sphere);
    elements("BoxElems", PhysicsElement::Box);
    elements("SphylElems", PhysicsElement::Sphyl);
    return best.hit && best.time < limit;
}

float body_reach(Object* setup) {
    float radius = 0.f;
    {
        if (!setup || !setup->package) return -1.f;
        const auto geom = apt::property(setup, "AggGeom");
        if (geom.field("ConvexElems").array().num) return -1.f;
        for (auto kind : {PhysicsElement::Box, PhysicsElement::Sphere, PhysicsElement::Sphyl}) {
            const auto array = geom.field(kind == PhysicsElement::Box ? "BoxElems" :
                kind == PhysicsElement::Sphere ? "SphereElems" : "SphylElems");
            for (int j = 0; j < array.array().num; ++j) {
                const auto elem = array.element(j);
                const auto tm = elem.field("TM");
                const auto center = tm.field("WPlane").as<Vec3>(PropKind::Struct);
                Vec3 axes[3];
                int n = 0;
                for (auto key : {"XPlane", "YPlane", "ZPlane"}) {
                    const auto v = tm.field(key).as<Vec3>(PropKind::Struct);
                    if (!(std::fabs(dot3(v, v) - 1.f) < kTiny)) return -1.f;
                    for (int k = 0; k < n; ++k)
                        if (!(std::fabs(dot3(v, axes[k])) < kTiny)) return -1.f;
                    axes[n++] = v;
                }
                auto dim = [&](const char* key) { return std::fabs(elem.field(key).as<float>(PropKind::Float)); };
                const Vec3 box{dim("X"), dim("Y"), dim("Z")};
                const float extent = kind == PhysicsElement::Box ? .5f * detmath::sqrt(dot3(box, box)) :
                    dim("Radius") + (kind == PhysicsElement::Sphyl ? .5f * dim("Length") : 0.f);
                const float distance = detmath::sqrt(dot3(center, center)) + extent;
                if (!std::isfinite(distance)) return -1.f;
                radius = std::max(radius, distance);
            }
        }
    }
    return radius;
}

const BodySet& body_set(World& w, AnimTreeRuntime& tree, Object* asset, Object* mesh, apt::Value bodies) {
    auto [it, fresh] = g_body_sets.try_emplace({asset, mesh});
    auto& set = it->second;
    if (!fresh && set.current()) return set;
    set = {};
    for (int i = 0; i < bodies.array().num; ++i)
        if (auto* setup = bodies.element(i).object()) set.names.push_back({setup, w.get_name(setup, "BoneName")});
    const auto* skeleton = tree.mesh();
    if (!skeleton) return set;
    float furthest = 0.f;
    for (int i = 0; i < bodies.array().num; ++i) {
        auto* setup = bodies.element(i).object();
        const float reach = body_reach(setup);
        if (reach < 0.f) return set;
        furthest = std::max(furthest, reach);
        const Name name = w.get_name(setup, "BoneName");
        int bone;
        if (tree.find_bone_index(name, &bone)) set.bodies.list.push_back({i, bone, reach, name});
    }
    set.bodies.bind(*skeleton);
    set.reach = furthest;
    return set;
}

// The triangles of one bone, whose matrix is `bone`. Keeps the earliest contact, before the step back of below. The sums
// stand in the order of the PC (0x00d51ce0, 0x005a5490, 0x00d5354b), so that the last bits agree too.
bool shoot_bone_triangles(const BoneTriangles& triangles, const Mat4& bone, Vec3 start, Vec3 end, CollisionHit& hit, int* material) {
    const float* m = bone.m;
    double sides[3][3], volume = 0;
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) {
            const float *a = m + 4 * ((r + 1) % 3), *b = m + 4 * ((r + 2) % 3);
            const int p = (k + 1) % 3, q = (k + 2) % 3;
            sides[r][k] = double(a[p]) * b[q] - double(a[q]) * b[p];
        }
    for (int k = 0; k < 3; ++k) volume += m[k] * sides[0][k];
    if (volume == 0.) return false;
    float back[4][3];  // the inverse matrix, rounded once
    for (int k = 0; k < 3; ++k) {
        double at = 0;
        for (int n = 0; n < 3; ++n) {
            const double turn = sides[k][n] / volume;
            back[n][k] = float(turn);
            at += m[12 + n] * turn;
        }
        back[3][k] = float(-at);
    }
    const auto x = [&](Vec3 p, int k) { return ((back[0][k] * p.x + back[2][k] * p.z) + back[1][k] * p.y) + back[3][k]; };
    const Vec3 from{x(start, 0), x(start, 1), x(start, 2)};
    const Vec3 to{x(end, 0), ((back[2][1] * end.z + back[1][1] * end.y) + back[0][1] * end.x) + back[3][1], x(end, 2)};
    float time;
    Vec3 n;
    if (!triangles.line_check(from, to, &time, &n, material) || (hit.hit && time >= hit.time)) return false;
    // The adjoint keeps the normal across the triangle under any scale, and a mirrored bone turns it round.
    const auto across = [&](int k) {
        const int p = (k + 1) % 3, q = (k + 2) % 3;
        const auto side = [&](int r) {
            const float *a = m + 4 * ((r + 1) % 3), *b = m + 4 * ((r + 2) % 3);
            return a[p] * b[q] - a[q] * b[p];
        };
        return (side(2) * n.z + side(1) * n.y) + side(0) * n.x;
    };
    n = {across(0), across(1), across(2)};
    const float square = (n.x * n.x + n.z * n.z) + n.y * n.y;
    hit = {};
    hit.hit = true;
    hit.time = time;
    hit.normal = square > 1e-8f ? vmul(n, detmath::refined_inverse_sqrt(square)) : Vec3{};
    if (volume < 0.) hit.normal = {-0.f - hit.normal.x, -0.f - hit.normal.y, -0.f - hit.normal.z};
    return true;
}

// The contact lies a tenth of the way before the triangle, at least .1 and at most 4 units (PC 0x00d53a52).
void step_back_from_triangle(CollisionHit& hit, Vec3 start, Vec3 end) {
    const Vec3 delta = vsub(end, start);
    const double distance = detmath::sqrt((double(delta.z) * delta.z + double(delta.y) * delta.y) + double(delta.x) * delta.x);
    const float least = float(double(.1f) / distance), most = float(4. / distance);
    hit.time = std::clamp(hit.time - std::min(most, std::max(.1f, least)), 0.f, 1.f);
    hit.location = vadd(vmul(delta, hit.time), start);
}

// USkeletalMeshComponent::LineCheck (PC 0x00d53060), the part for a mesh that names PerPolyCollisionBones: a shot
// tests the triangles of those bones. One riot shield is the only such mesh of the campaign.
void bone_triangle_line_check(World& w, Object* component, Object* mesh, Vec3 start, Vec3 end, CollisionHit& best) {
    auto* tree = animtree_runtime(w, component);
    const auto named = apt::property(mesh, "PerPolyCollisionBones");
    AnimTreeRuntime::BoneMatrices pose;
    if (!tree || !tree->bone_matrices(pose, false, true)) return;  // a shield has no animation tree
    const auto* skeleton = pose.mesh;
    if (!skeleton || skeleton->bone_triangles.empty()) return;
    const int count = std::min(named.array().num, int(skeleton->bone_triangles.size()));
    CollisionHit found;
    for (int i = 0; i < count; ++i) {
        const Name name = named.element(i).as<Name>(PropKind::Name);
        int index, material;
        Mat4 bone;
        if (!tree->find_bone_index(name, &index) || !pose.get(index, bone) ||
            !shoot_bone_triangles(skeleton->bone_triangles[size_t(i)], bone, start, end, found, &material)) continue;
        found.bone_name = name;
        found.material_interface = size_t(material) < skeleton->materials.size() ? skeleton->materials[size_t(material)] : nullptr;
    }
    if (!found.hit) return;
    step_back_from_triangle(found, start, end);
    if (best.hit && found.time >= best.time) return;
    found.component = component;
    found.source = CollisionSource::Synthetic;
    best = found;
}

// USkeletalMeshComponent::LineCheck -> UPhysicsAsset::LineCheck. The pawn's
// movement cylinder does not bound the animated limbs. A hit later than
// `latest` may stay out, because it changes nothing for the caller.
// No point of a body of this mesh is further than this from the actor. Negative: not known.
// It allows for rotation, scale removal and float roundoff.
float skeletal_reach(World& w, Object* actor, Object* component, Object* mesh, AnimTreeRuntime& tree, const BodySet& set, float scale) {
    const float reach = tree.trace_reach(actor, mesh);
    if (reach < 0.f) return -1.f;
    const auto shift = vsub(w.get_vec(component, "Translation"), w.get_vec(actor, "PrePivot"));
    const float draw = std::fabs(w.get_vec(actor, "DrawScale3D").x * w.get_float(actor, "DrawScale"));
    return 1.f + 1.01f * (draw * detmath::sqrt(dot3(shift, shift)) + scale * (reach + set.reach));
}

void skeletal_line_check(World& w, Object* actor, Object* component, const ActorLineTrace& script,
                         Vec3 start, Vec3 end, float latest, CollisionHit& best) {
    if (!component || !script_shape_enabled(actor, component, {}, &script)) return;
    auto* mesh = w.get_object(component, "SkeletalMesh");
    if (!mesh) return;
    const bool triangles = apt::property(mesh, "PerPolyCollisionBones").array().num;
    if (!apt::property(mesh, "bUseSimpleLineCollision").flag() || (script.complex && triangles)) {
        if (triangles) bone_triangle_line_check(w, component, mesh, start, end, best);
        return;
    }
    auto* asset = w.get_object(component, "PhysicsAsset");
    const auto bodies = apt::property(asset, "BodySetup");
    if (!bodies.array().num) return;
    const Vec3 a = w.get_vec(actor, "DrawScale3D"), b = w.get_vec(component, "Scale3D");
    const float factor = w.get_float(actor, "DrawScale") * w.get_float(component, "Scale");
    const Vec3 scale = vmul({a.x*b.x, a.y*b.y, a.z*b.z}, factor);
    if (std::fabs(scale.x-scale.y) >= kTiny || std::fabs(scale.y-scale.z) >= kTiny) return;
    auto* tree = animtree_runtime(w, component);
    if (!tree) return;
    const Vec3 delta = vsub(end, start);
    const float length = detmath::sqrt(dot3(delta, delta));
    const bool measured = length > 1.f && length < 1.e6f;
    // Does the segment stay clear of a ball, or reach it later than `latest`?
    // Allow for rotation, scale removal and float roundoff.
    auto clear = [&](Vec3 centre, float radius) {
        const float room = 1.f + 1.01f * radius;
        const Vec3 along = vmul(delta, 1.f / length), to = vsub(centre, start);
        const float ahead = dot3(to, along);
        const Vec3 aside = vsub(to, vmul(along, std::clamp(ahead, 0.f, length)));
        return dot3(aside, aside) > room * room || ahead - room > latest * length;
    };
    bool reject = false;
    const BodySet* set = nullptr;
    if (!me_skel_slow && asset->package && a.x == a.y && a.y == a.z &&
        b.x == b.y && b.y == b.z && scale.x > 0.f) {
        set = &body_set(w, *tree, asset, mesh, bodies);
        if (set->reach < 0.f) set = nullptr;
    }
    if (set) {
        const bool balls = measured && !skel_ball_slow;
        Vec3 centre;
        float radius;
        if (balls && tree->body_ball(actor, mesh, set->bodies, scale.x, true, &centre, &radius)) {
            reject = clear(centre, radius);
        } else if (const float r = skeletal_reach(w, actor, component, mesh, *tree, *set, scale.x); r >= 0.f) {
            const auto at = w.get_vec(actor, "Location");
            auto outside = [r](float x, float y, float c) {
                return (x < c-r && y < c-r) || (x > c+r && y > c+r);
            };
            // The box keeps nearly everything along a diagonal shot.
            reject = outside(start.x,end.x,at.x) || outside(start.y,end.y,at.y) || outside(start.z,end.z,at.z) ||
                     (measured && !skel_ray_slow && clear(at, r));
            if (!reject && balls && tree->body_ball(actor, mesh, set->bodies, scale.x, false, &centre, &radius))
                reject = clear(centre, radius);
        }
    }
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_CHECK_SKEL") != nullptr;
    if (reject && !check) return;
#else
    if (reject) return;
#endif
    AnimTreeRuntime::BoneMatrices pose;
    if (!tree->bone_matrices(pose, true)) return;
    // True when the ray starts inside the body and no other can be earlier.
    auto body = [&](CollisionHit& result, int i, Object* setup, Mat4& bone) {
        if (!remove_body_scale(bone) ||
            !aggregate_line_check(apt::property(setup, "AggGeom"), bone, scale.x, start, end, result)) return false;
        result.component = component;
        result.bone_name = w.get_name(setup, "BoneName");
        result.item = i;
        result.producer_phys_material = w.get_object(setup, "PhysMaterial");
        result.source = CollisionSource::Synthetic;
        return result.time == 0.f;
    };
    std::vector<int> bones, items;
    auto every = [&](CollisionHit& result) {
        bones.clear();
        items.clear();
        for (int i = 0; i < bodies.array().num; ++i) {
            auto* setup = bodies.element(i).object();
            int index;
            if (!apt::property(setup, "bBlockZeroExtent").flag() ||
                !tree->find_bone_index(w.get_name(setup, "BoneName"), &index)) continue;
            bones.push_back(index);
            items.push_back(i);
        }
        pose.prepare(bones);
        for (size_t n = 0; n < items.size(); ++n) {
            Mat4 bone;
            if (!pose.get(bones[n], bone)) continue;
            if (body(result, items[n], bodies.element(items[n]).object(), bone)) break;
        }
    };
    auto near = [&](CollisionHit& result) {
        bones.clear();
        for (const auto& one : set->bodies.list) bones.push_back(one.bone);
        pose.prepare(bones);
        for (const auto& one : set->bodies.list) {
            Mat4 bone;
            if (!pose.get(one.bone, bone) || clear(column(bone, 3), scale.x * one.reach)) continue;
            auto* setup = bodies.element(one.item).object();
            if (!apt::property(setup, "bBlockZeroExtent").flag() || w.get_name(setup, "BoneName") != one.name) continue;
            if (body(result, one.item, setup, bone)) break;
        }
    };
    const bool quick = set && measured && !skel_bodies_slow;
#if ME_HOST_CHECKS
    if (check) {
        struct Audit {
            unsigned long long rejected = 0, tested = 0, differences = 0;
            ~Audit() {
                std::fprintf(stderr, "ME_CHECK_SKEL rejected=%llu tested=%llu differences=%llu\n",
                             rejected, tested, differences);
            }
        };
        static Audit audit;
        CollisionHit whole = reject ? CollisionHit{} : best, some = whole;
        every(whole);
        if (reject) ++audit.rejected;
        else {
            ++audit.tested;
            quick ? near(some) : every(some);
        }
        // A hit later than `latest` may be missing. Every other must be the same.
        const bool matters = whole.hit && whole.time <= latest;
        if (matters ? !some.hit || some.time != whole.time || some.item != whole.item ||
                          some.component != whole.component || some.bone_name != whole.bone_name ||
                          std::memcmp(&some.normal, &whole.normal, sizeof some.normal) ||
                          std::memcmp(&some.location, &whole.location, sizeof some.location)
                    : some.hit && some.time <= latest) {
            ++audit.differences;
            throw std::logic_error("skeletal trace skipped a hit: " + actor->path());
        }
        if (reject) return;
    }
#endif
    quick ? near(best) : every(best);
}

// UCylinderComponent::LineCheck (GOG 0x00d33630): the box counts as a cylinder of the radius extent.x.
bool sweep_cylinder_component(const ActorShape& shape, const Vec3& start, const Vec3& end,
                              const Vec3& extent, CollisionHit* hit) {
    CylinderAnswer answer;
    if (!cylinder_line_check({shape.location, shape.half_extent.x, shape.half_extent.z}, start, end, extent, &answer)) return false;
    hit->hit = true;
    hit->time = answer.time;
    hit->location = answer.location;
    hit->normal = answer.normal;
    hit->component = shape.component;
    hit->source = CollisionSource::Synthetic;
    return true;
}

// The second cylinder of a TdPawn, his ActorCylinderComponent, wider than the one he moves with.
// ATdPawn::ShouldTrace (PC 0x012c3800) shows it to the sweep of a TdPawn alone, and ATdBotPawn's
// (0x012c3e00) to that of a TdPlayerPawn alone. Empty for every other source.
ActorShape second_cylinder(const Object* actor, const Object* source, bool ray) {
    ActorShape s;
    if (!source || !actor->props || !class_contains(actor, TdPawnClass) ||
        !class_contains(source, class_contains(actor, TdBot) ? TdPlayer : TdPawnClass)) return s;
    auto* component = object_prop(actor, ActorCylinder);
    if (!class_contains(component, CylinderComp) || !trace_flag(component, ComponentCollides) ||
        !trace_flag(component, ray ? BlockZeroExtent : BlockNonZeroExtent)) return s;
    const float r = float_prop(component, own_prop(component, CollisionRadius), 0.f);
    const float h = float_prop(component, own_prop(component, CollisionHeight), 0.f);
    if (!(r > 0.01f && h > 0.01f)) return s;
    s.kind = ActorShape::Kind::Cylinder;
    s.component = component;
    s.location = live_field(actor, Location).as<Vec3>(PropKind::Struct);
    s.half_extent = {r, r, h};
    return s;
}

// Every cylinder is round for a box on the PC, whoever asks and whatever carries it.
bool round_for(World& w, const ActorShape& shape) {
    return shape.kind == ActorShape::Kind::Cylinder && w.linker().profile() == GameProfile::MirrorsEdge && !square_cylinders;
}

bool line_check_movement_shape(World& w, Object* actor, const ActorShape& shape, const Vec3& start,
                               const Vec3& end, const Vec3& extent, const ActorLineTrace* script,
                               CollisionHit* hit) {
    if (!shape.valid()) return false;
    // UCylinderComponent's initial-overlap lane only admits further inward
    // motion in XY. An upward extent trace can leave a trigger at its origin.
    const bool swept = extent.x != 0.f || extent.y != 0.f || extent.z != 0.f;
    if (round_for(w, shape) || (script && shape.kind == ActorShape::Kind::Cylinder && w.linker().profile() == GameProfile::MirrorsEdge))
        return sweep_cylinder_component(shape, start, end, extent, hit) &&
               script_shape_enabled(actor, shape.component, extent, script);
    if (script && swept && shape.kind == ActorShape::Kind::Cylinder) {
        const Vec3 offset = vsub(start, shape.location);
        const float radius = shape.half_extent.x + extent.x;
        const float radial_sq = offset.x * offset.x + offset.y * offset.y;
        if (radial_sq - radius * radius < 1.f && std::fabs(offset.z) < shape.half_extent.z + extent.z) {
            const Vec3 delta = vsub(end, start);
            if (offset.x * delta.x + offset.y * delta.y >= -0.1f) return false;
        }
    }
    // Only intersections need the component flags and both ownership walks.
    return shape_sweep(shape, start, end, extent, hit) &&
           script_shape_enabled(actor, shape.component, extent, script);
}

bool line_check_actor_shape(World& w, Object* actor, Object* source, const Vec3& start, const Vec3& end,
                            const Vec3& extent, const ActorLineTrace* script, CollisionHit* hit,
                            float latest = 1.f) {
    bool found = line_check_movement_shape(w, actor, actor_shape(w, actor), start, end, extent, script, hit);
    const bool ray = extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
    if (const auto second = second_cylinder(actor, script ? script->source : source, ray); second.valid()) {
        CollisionHit h;
        if (line_check_movement_shape(w, actor, second, start, end, extent, script, &h) &&
            (!found || h.time < hit->time)) {
            *hit = h;
            found = true;
        }
    }
    if (!script || script->targets != ActorTraceTargets::Projectile ||
        extent.x || extent.y || extent.z || w.linker().profile() != GameProfile::MirrorsEdge ||
        !class_contains(actor, Pawn) || !apt::is_a(actor, "TdPawn")) return found;

    // A geometrical cylinder hit may have failed the component flag check.
    if (!found) *hit = {};
    auto* third = w.get_object(actor, "Mesh3p");
    auto* mesh = w.get_object(actor, "Mesh");
    skeletal_line_check(w, actor, third, *script, start, end, latest, *hit);
    if (mesh != third) skeletal_line_check(w, actor, mesh, *script, start, end, latest, *hit);
    // What hangs on his body belongs to him (USkeletalMeshComponent::AttachComponent, PC 0x00d24e40), so a shot that
    // meets the shield of a riot policeman hits him, with the shield as HitComponent.
    if (third) {
        const auto hung = apt::property(third, "Attachments");
        for (int i = 0; i < hung.array().num; ++i) {
            auto* component = hung.element(i).field("Component").object();
            if (!component || !script_shape_enabled(actor, component, {}, script) ||
                !apt::is_a(component, "SkeletalMeshComponent")) continue;
            auto* shape = w.get_object(component, "SkeletalMesh");
            if (shape && apt::property(shape, "PerPolyCollisionBones").array().num)
                skeletal_line_check(w, actor, component, *script, start, end, latest, *hit);
        }
    }
    return hit->hit;
}

}  // namespace

void npc_set_skip_desired_blocking(World& world, Object* pawn, bool skip) {
    if (pawn && pawn->is_a(world.linker().find_class("AliceGame.AliceGameKynapsePawn")))
        pawn->skip_desired_npc_blocking = skip;
}

CollisionActorFilter blocking_volume_trace_filter(const Object* source, uint32_t flags) {
    return [source, flags](const Object* candidate) {
        if (!candidate || !candidate->cls) return true;
        const auto& cls = collision_class(candidate->cls);
        if (!td_volume_allows_trace(cls, candidate, source, flags)) return false;
        if (!cls.types[BlockingVolume]) return true;
        // Match APawn::IsPlayerPawn using the current controller's player flag.
        const auto* source_class = source && source->cls ? &collision_class(source->cls) : nullptr;
        const bool pawn = source_class && source_class->types[Pawn];
        const bool player = pawn && bool_prop(object_prop(source, source_class->fields[PawnController]), IsPlayer);
        const bool skip_desired = skips_desired_blocking(source, source_class);
        if (skip_desired && bool_prop(candidate, cls.fields[BlockingDesiredNPC])) return false;
        // The exclusion volume's specialized ShouldTrace runs before the
        // world-geometry branch of IsBlockedBy.
        if (cls.types[KynapseExclusionVolume])
            return (flags & kTraceIncludeKynapseExclusion) ||
                   (pawn && !player && bool_prop(candidate, cls.fields[BlockNPCOnly]));
        return !(player && bool_prop(candidate, cls.fields[BlockNPCOnly]));
    };
}

bool actor_blocking_sweep(World& w, Object* self, const Vec3& start, const Vec3& end,
                          float radius, float half_height, CollisionHit* hit, bool retail_extent,
                          bool ignore_bases) {
    const bool mirrors_edge = w.linker().profile() == GameProfile::MirrorsEdge, td = retail_extent && mirrors_edge;
    const float r = td ? radius : radius * (retail_extent ? kRetailMoveExtentScale : 0.70710678f);
    const Vec3 extent{r, r, half_height};
    const bool moving_pawn = class_contains(self, Pawn);
    bool found = false;
    CollisionHit best;
    auto consider = [&](Object* other) {
        if (!other || other == self || !other->props || !other->cls || !w.is_live(other)) return;
        const auto& cls = collision_class(other->cls);
        if (!bool_prop(other, cls.fields[BlockActors]) || !bool_prop(other, cls.fields[CollideActors])) return;
        // Normal walking hits its own floor. A move requested by that floor
        // uses MOVE_IgnoreBases so the platform cannot block its passenger.
        if (ignore_bases && is_based_on(self, other)) return;
        if (in_world_geometry(other, cls) || is_volume(other) || is_based_on(other, self)) return;
        const ActorShape os = actor_shape(w, other);
        if (!os.valid() || os.kind == ActorShape::Kind::Bounds) return;
        const auto test = [&](const ActorShape& body) {
            if (retail_extent && actor_physics(self) == PHYS_Slide &&
                !retail_move_blocker(self, other, body.component)) return;
            CollisionHit h;
            if (moving_pawn && cls.types[Pawn]) {
                // The sweep is pure. A miss needs no ownership or blocking policy.
                const float width = td ? radius : (retail_extent ? r : radius) * 1.001f;
                const bool blocked = body.kind == ActorShape::Kind::Cylinder
                    ? sweep_cylinder_component(body, start, end, {width, width, half_height}, &h)
                    : shape_sweep(body, start, end, extent, &h);
                if (!blocked) return;
                if (perf::on) perf::bump(perf::kTraceCandidate);
                if (!bool_prop(self, CollideActors) || !blocks_source(self, other, body.component) ||
                    !trace_flag(body.component, ComponentCollides) ||
                    !trace_flag(body.component, BlockNonZeroExtent) ||
                    is_owned_by(other, self) || is_owned_by(self, other)) return;
            } else if ((retail_extent && round_for(w, body) ? !sweep_cylinder_component(body, start, end, extent, &h)
                                                           : !shape_sweep(body, start, end, extent, &h)) ||
                       (mirrors_edge && !(trace_flag(body.component, ComponentCollides) &&
                                          trace_flag(body.component, ComponentBlocksActors)))) {
                return;
            }
            if (found && h.time >= best.time) return;
            h.actor = other;
            best = h;
            found = true;
        };
        test(os);
        if (const auto second = second_cylinder(other, self, false); second.valid()) test(second);
    };
    if (const auto* gates = TouchBroadphase::blockers(w, true)) {
        // Only a pawn against the cylinder of a pawn takes the cylinder sweep.
        const float width = td ? radius : (retail_extent ? r : radius) * 1.001f;
        const Vec3 wide{width, width, half_height};
        for (const auto& gate : *gates) {
            if (!gate.enabled()) continue;
            if (moving_pawn && gate.place.pawn && !actor_scan_slow && gate.place.clear(gate.actor, start, end, wide)) {
#if ME_HOST_CHECKS
                if (check_actor_scan()) {
                    CollisionHit h;
                    const ActorShape shape = actor_shape(w, gate.actor);
                    const ActorShape second = second_cylinder(gate.actor, self, false);
                    audit_actor_scan(gate.actor, shape.kind == ActorShape::Kind::Cylinder &&
                                                     !sweep_cylinder_component(shape, start, end, wide, &h) &&
                                                     !(second.valid() &&
                                                       sweep_cylinder_component(second, start, end, wide, &h)));
                }
#endif
                continue;
            }
            consider(gate.actor);
        }
    } else {
        for (Object* other : w.motion_candidates(true)) consider(other);
    }
    if (found && hit) *hit = best;
    return found;
}

std::vector<CollisionHit> actor_trace_hits(World& w, Object* self, const Vec3& start,
                                           const Vec3& end, const Vec3& extent,
                                           bool only_blocking, const ActorLineTrace* script) {
    std::vector<CollisionHit> out;
    const auto filter = script ? CollisionActorFilter{} : blocking_volume_trace_filter(self);
    for (Object* other : w.motion_candidates()) {
        if (!trace_actor_candidate(w, other, self, only_blocking, script)) continue;
        if (filter && !filter(other)) continue;
        CollisionHit h;
        if (!line_check_actor_shape(w, other, self, start, end, extent, script, &h)) continue;
        h.actor = other;
        out.push_back(h);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const CollisionHit& a, const CollisionHit& b) { return a.time < b.time; });
    return out;
}

void me_trace::WalkBlockers::read(World& w, Object* pawn, const ActorLineTrace& policy) {
    auto append = [&](Object* actor) {
        if (!trace_actor_candidate(w, actor, pawn, true, &policy)) return;
        const auto shape = actor_shape(w, actor);
        if (shape.valid()) actors_.push_back({actor, shape});
        // The walk only sweeps: a ray asks actor_trace.
        const auto second = second_cylinder(actor, policy.source, false);
        if (second.valid()) actors_.push_back({actor, second});
    };
    if (const auto* gates = TouchBroadphase::blockers(w, false)) {
        for (const auto& gate : *gates)
            if (gate.enabled()) append(gate.actor);
    } else {
        for (auto* actor : w.motion_candidates()) append(actor);
    }
    ready_ = true;
}

bool me_trace::WalkBlockers::same(const WalkBlockers& other) const {
    return std::equal(actors_.begin(), actors_.end(), other.actors_.begin(), other.actors_.end(), [](const auto& a, const auto& b) {
        const ActorShape &x = a.shape, &y = b.shape;
        return a.actor == b.actor && x.kind == y.kind && x.component == y.component && x.blocks == y.blocks &&
               !std::memcmp(&x.location, &y.location, sizeof x.location) &&
               !std::memcmp(&x.half_extent, &y.half_extent, sizeof x.half_extent);
    });
}

bool me_trace::WalkBlockers::trace(World& w, Object* pawn, Vec3 start, Vec3 end, Vec3 extent,
                                   const ActorLineTrace& policy, CollisionHit* hit) {
    perf::RootZone<perf::RootCollision> root;
    perf::Zone zone(perf::kActorTrace);
    if (!ready_) read(w, pawn, policy);

    bool found = false;
    for (const auto& candidate : actors_) {
        CollisionHit h;
        if (!line_check_movement_shape(w, candidate.actor, candidate.shape, start, end, extent, &policy, &h))
            continue;
        if (found && !(h.time < hit->time)) continue;
        h.actor = candidate.actor;
        *hit = h;
        found = true;
        if (h.time == 0.f) break;
    }
    return found;
}

bool actor_trace(World& w, Object* self, const Vec3& start, const Vec3& end,
                 const Vec3& extent, bool only_blocking, CollisionHit* hit,
                 const ActorLineTrace* script) {
    perf::RootZone<perf::RootCollision> root;
    perf::Zone zone(perf::kActorTrace);
    // One pass for the earliest hit: the sorted vector this replaced allocated
    // per call and did not change which hit a trace reports.
    bool found = false;
    CollisionHit best;
    const auto filter = script ? CollisionActorFilter{} : blocking_volume_trace_filter(self);
    auto consider = [&](Object* other) {
        if (perf::on) perf::bump(perf::kTraceCandidate);
        if (!trace_actor_candidate(w, other, self, only_blocking, script)) return false;
        if (filter && !filter(other)) return false;
        CollisionHit h;
        const float latest = std::min(script ? script->latest : 1.f, found ? best.time : 1.f);
        if (!line_check_actor_shape(w, other, self, start, end, extent, script, &h, latest)) return false;
        if (found && !(h.time < best.time)) return false;
        h.actor = other;
        best = h;
        found = true;
        // t is the entry fraction of the sweep inside [0, 1] and the loop
        // keeps the first actor at the smallest t (a tie never replaces the
        // earlier one), so nothing after an actor entered at the start can
        // change the answer. The pawn stand/trigger probes hit at t = 0
        // inside the first few hundred actors.
        return h.time == 0.f;
    };
    // Leave out at once an actor who cannot be a target. The limbs of a pawn
    // reach out of its cylinder, and a ray at projectile targets tests them.
    // Every other cylinder far from the line is a miss whatever the filters say.
    const bool places = script && !actor_scan_slow && w.linker().profile() == GameProfile::MirrorsEdge;
    const bool limbs = script && script->targets == ActorTraceTargets::Projectile &&
                       extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
    const bool targets = script && script->targets == ActorTraceTargets::Projectile && !script->physics_volumes;
    auto far = [&](Object* other, const CylinderPlace& place) {
        if (!places || (!place.no_script && !(targets && place.no_target(other)) &&
                        ((limbs && place.pawn) || !place.clear(other, start, end, extent)))) return false;
#if ME_HOST_CHECKS
        if (check_actor_scan()) {
            CollisionHit h;
            audit_actor_scan(other, !trace_actor_candidate(w, other, self, only_blocking, script) ||
                                        !line_check_actor_shape(w, other, self, start, end, extent, script, &h));
        }
#endif
        if (perf::on) perf::bump(perf::kTraceCandidate);
        return true;
    };
    if (script && script->among) {
        for (Object* other : *script->among)
            if (consider(other)) break;
    } else if (const auto* gates = only_blocking && script ? TouchBroadphase::blockers(w, false) : nullptr) {
        for (const auto& gate : *gates)
            if (gate.enabled() && !far(gate.actor, gate.place) && consider(gate.actor)) break;
    } else if (const auto* aims = places && targets ? TouchBroadphase::aims(w) : nullptr) {
        for (const auto& aim : *aims)
            if (!far(aim.actor, aim.place) && consider(aim.actor)) break;
    } else if (const auto* list = places ? TouchBroadphase::places(w) : nullptr) {
        const auto& actors = w.motion_candidates();
        for (size_t i = 0; i < actors.size(); ++i)
            if (actors[i] && !far(actors[i], (*list)[i]) && consider(actors[i])) break;
    } else {
        for (Object* other : w.motion_candidates())
            if (consider(other)) break;
    }
    if (found && hit) *hit = best;
    return found;
}

ActorsOnLine actors_on_line(World& w, Object* self, const Vec3& start, const Vec3& end, float soon,
                            const ActorLineTrace& script, const std::function<bool(Object*)>& wanted) {
    ActorsOnLine out;
    const auto* gates = TouchBroadphase::blockers(w, false);
    if (!gates) return {true, true};
    for (const auto& gate : *gates) {
        if (!gate.enabled() || gate.place.no_script || gate.place.clear(gate.actor, start, end, {}) ||
            !trace_actor_candidate(w, gate.actor, self, true, &script)) continue;
        CollisionHit h;
        if (!line_check_actor_shape(w, gate.actor, self, start, end, {}, &script, &h)) continue;
        out.soon = out.soon || h.time <= soon;
        out.wanted = out.wanted || wanted(gate.actor);
        if (out.soon || out.wanted) break;  // the caller casts the line in both cases
    }
    return out;
}

std::vector<Object*> actor_trace_candidates(World& w, Object* self, bool only_blocking, const ActorLineTrace& script,
                                            const Vec3& centre, const Vec3& half) {
    // True when no body of the pawn comes near the box. The same bound as for one ray.
    const float box = detmath::sqrt(dot3(half, half));
    const auto bodies_far = [&](Object* pawn) {
        if (me_skel_slow) return false;
        const Vec3 away = vsub(centre, w.get_vec(pawn, "Location")), a = w.get_vec(pawn, "DrawScale3D");
        for (const char* name : {"Mesh3p", "Mesh"}) {
            auto* component = w.get_object(pawn, name);
            if (!component) continue;
            auto* mesh = w.get_object(component, "SkeletalMesh");
            auto* asset = w.get_object(component, "PhysicsAsset");
            auto* tree = animtree_runtime(w, component);
            const auto setups = apt::property(asset, "BodySetup");
            const Vec3 b = w.get_vec(component, "Scale3D");
            const float scale = a.x * b.x * w.get_float(pawn, "DrawScale") * w.get_float(component, "Scale");
            if (!mesh || !tree || !asset || !asset->package || !setups.array().num || !(scale > 0.f) || a.x != a.y ||
                a.y != a.z || b.x != b.y || b.y != b.z) return false;
            const auto& set = body_set(w, *tree, asset, mesh, setups);
            const float reach = set.reach < 0.f ? -1.f : skeletal_reach(w, pawn, component, mesh, *tree, set, scale);
            const float room = reach + box;
            if (!(reach >= 0.f && dot3(away, away) > room * room)) return false;
        }
        return true;
    };
    std::vector<Object*> out;
    const auto look = [&](Object* other, const CylinderPlace* place) {
        if (place && place->no_script) return;
        const bool clear = place && place->clear(other, centre, centre, half);
        if (clear && !place->pawn) return;
        if (!trace_actor_candidate(w, other, self, only_blocking, &script)) return;
        if (clear && bodies_far(other)) return;
        out.push_back(other);
    };
    const bool scan = !actor_scan_slow && w.linker().profile() == GameProfile::MirrorsEdge;
    if (scan && !only_blocking && script.targets == ActorTraceTargets::Projectile && !script.physics_volumes)
        if (const auto* aims = TouchBroadphase::aims(w)) {
            for (const auto& aim : *aims)
                if (!aim.place.no_target(aim.actor)) look(aim.actor, &aim.place);
#if ME_HOST_CHECKS
            if (check_particle_scan()) {
                const auto quick = std::exchange(out, {});
                const auto& all = w.motion_candidates();
                const auto& places = *TouchBroadphase::places(w);
                for (size_t i = 0; i < all.size(); ++i) look(all[i], all[i] ? &places[i] : nullptr);
                if (out != quick) throw std::logic_error("the particles of " + (self ? self->path() : "nobody") + " missed a target");
            }
#endif
            return out;
        }
    const auto* list = scan ? TouchBroadphase::places(w) : nullptr;
    const auto& actors = w.motion_candidates();
    for (size_t i = 0; i < actors.size(); ++i) look(actors[i], list && actors[i] ? &(*list)[i] : nullptr);
    return out;
}

namespace { void forget_pairs(const ObjectSet& removed); }

void actor_collision_remove(World& world, const ObjectSet& removed) {
    // Snapshot only the affected pairs. Callbacks can edit both tables.
    // Collect volumes after UnTouch, as before.
    using Pair = std::pair<Object*, Object*>;
    std::vector<Pair> pairs;
    auto sort_pairs = [&] {
        std::sort(pairs.begin(), pairs.end(), [&](const Pair& a, const Pair& b) {
            const auto& vm = world.vm();
            if (a.first != b.first) return vm.object_order(a.first) < vm.object_order(b.first);
            return vm.object_order(a.second) < vm.object_order(b.second);
        });
    };
    for (const auto& [key, others] : g_touching) {
        if (key.first != world.generation()) continue;
        for (Object* other : others)
            if (removed.count(key.second) || removed.count(other)) pairs.emplace_back(key.second, other);
    }
    sort_pairs();
    for (const auto& [pawn, other] : pairs)
        touch_end(world, pawn, other, actor_shape(world, pawn), actor_shape(world, other));
    for (auto it = g_touching.begin(); it != g_touching.end(); )
        if (it->first.first == world.generation() && removed.count(it->first.second)) it = g_touching.erase(it);
        else ++it;
    pairs.clear();
    for (const auto& [key, volumes] : g_volumes) {
        if (key.first != world.generation()) continue;
        for (const auto& entry : volumes)
            if (removed.count(key.second) || removed.count(entry.first)) pairs.emplace_back(key.second, entry.first);
    }
    sort_pairs();
    for (const auto& pair : pairs) {
        auto* pawn = pair.first;
        auto* vol = pair.second;
        world.event_parms(vol, "ActorLeavingVolume", [&](Function* fn, uint8_t* p) {
            fill_object(fn, p, "Other", pawn);
        });
        if (world.get_object(pawn, "PhysicsVolume") == vol) {
            if (resolves_pawn_zone(world, pawn))
                world.call_with_object(vol, names().make("PawnLeavingVolume"), pawn, "PawnLeavingVolume");
            world.set_object(pawn, "PhysicsVolume", nullptr);
            world.event_parms(pawn, "PhysicsVolumeChange", [&](Function* fn, uint8_t* p) {
                fill_object(fn, p, "NewVolume", nullptr);
            });
        }
        volume_end(world, pawn, vol);
    }
    actor_collision_forget_objects(world, removed);
}

void actor_collision_forget_objects(const ObjectSet& removed) {
    forget_pairs(removed);
    // The removed objects are about to be freed and their addresses can be
    // reused before the next query; drop every broad-phase entry.
    ++g_touch_epoch;
}

void actor_collision_forget_objects(World& world, const ObjectSet& removed) {
    // First the entries: they read the shapes of the volumes.
    const uint64_t shapes = g_volume_shape_generation;
    TouchBroadphase::leave(world, removed, false);
    forget_pairs(removed);
    TouchBroadphase::shapes_left(world, shapes);
}

void actor_collision_leave(World& world, const ObjectSet& removed) {
    TouchBroadphase::leave(world, removed, true);
}

namespace {
void forget_pairs(const ObjectSet& removed) {
    g_body_sets.clear();
    // The final unload set: objects Destroyed created are in it too. Walk the
    // small per-pawn sets, not the removal set (tens of thousands of objects).
    for (auto it = g_touching.begin(); it != g_touching.end(); ) {
        Object* pawn = it->first.second;
        const bool drop = removed.count(pawn);
        auto& others = it->second;
        for (auto other = others.begin(); other != others.end(); ) {
            if (drop || removed.count(*other)) {
                touching_remove(pawn, *other);
                touching_remove(*other, pawn);
                other = others.erase(other);
            } else ++other;
        }
        it = drop ? g_touching.erase(it) : std::next(it);
    }
    for (auto it = g_volumes.begin(); it != g_volumes.end(); ) {
        Object* pawn = it->first.second;
        const bool drop = removed.count(pawn);
        auto& inside = it->second;
        for (auto pair = inside.begin(); pair != inside.end(); ) {
            if (drop || removed.count(pair->first)) {
                if (pair->second) {
                    touching_remove(pawn, pair->first);
                    touching_remove(pair->first, pawn);
                }
                pair = inside.erase(pair);
            } else ++pair;
        }
        it = drop ? g_volumes.erase(it) : std::next(it);
    }
    for (auto it = g_volume_shapes.begin(); it != g_volume_shapes.end(); ) {
        if (removed.count(it->first) || removed.count(it->second.shape.component)) {
            it = g_volume_shapes.erase(it);
            ++g_volume_shape_generation;
        } else ++it;
    }
}
}  // namespace

}  // namespace amr
