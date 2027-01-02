#include "particle_life.h"
#include "perf.h"
#include "particle_source.h"
// Animation tree runtime (animtree.h): component tree instances, node ticking,
// blending and pose evaluation for the game's own AnimTree classes.
#include "animtree.h"
#include "activation_timing.h"
#include "audio_runtime.h"
#include "face_anim.h"
#include "me_body.h"
#include "me_matinee.h"
#include "me_parkour.h"
#include "me_ragdoll.h"
#include "me_rigid_body.h"
#include "me_world.h"
#include "morph.h"
#include "npc_notifies.h"
#include "pose_plan.h"
#include "kismet.h"
#include "weapon_contact.h"
#include "work_counts.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "anim.h"
#include "anim_sampling.h"
#include "decode_ahead.h"
#include "field_row.h"
#include "detmath.h"
#include "linker.h"
#include "mesh.h"
#include "package.h"
#include "props.h"
#include "spawn_cost.h"
#include "world.h"
#include "collision.h"
#include "foot_placement.h"
#include "host_checks.h"
#include "me_trace.h"
#include "movement.h"
#include "script.h"

namespace amr {
bool defer_unseen = std::getenv("ME_DEFER_UNSEEN") != nullptr;
bool pose_chain_slow = std::getenv("ME_POSE_CHAIN_SLOW") != nullptr;
bool feet_off = std::getenv("ME_FEET_OFF") != nullptr;
bool nodes_slow = std::getenv("ME_NODES_SLOW") != nullptr;
bool node_rows_slow = std::getenv("ME_NODE_ROWS_SLOW") != nullptr;
bool reach_walk_slow = std::getenv("ME_REACH_WALK_SLOW") != nullptr;
int old_poses = std::getenv("ME_OLD_POSES") ? std::atoi(std::getenv("ME_OLD_POSES")) : 0;
bool bot_heads_off = std::getenv("ME_BOT_HEADS_OFF") != nullptr;
bool idle_nodes_slow = std::getenv("ME_IDLE_NODES_SLOW") != nullptr;
bool mesh_frame_slow = std::getenv("ME_MESH_FRAME_SLOW") != nullptr;
bool full_skel_mesh = std::getenv("ME_FULL_SKEL_MESH") != nullptr;
enum class SelectorKind : uint8_t;
namespace {

constexpr float kEpsilon = 1e-4f;
constexpr float kPi = 3.1415926535897932f;
constexpr double kConfiguredBlendOutThreshold = -0.0001;

// --- property access --------------------------------------------------------
Property* prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}
bool get_bool(Object* o, const char* name, bool fallback = false) {
    Property* p = prop(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return fallback;
    return bool_get(p, o->props + p->offset);
}
// Same reads/writes through a previously resolved Property (see the per-node
// cache in AnimSequenceState): same kinds and fallback rules as above.
bool read_bool(Object* o, const Property* p, bool fallback = false) {
    if (!p || p->pk != PropKind::Bool || !o->props) return fallback;
    return bool_get(p, o->props + p->offset);
}
float read_float(Object* o, const Property* p, float fallback = 0.f) {
    if (!p || p->pk != PropKind::Float || !o->props) return fallback;
    float v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
void write_float(Object* o, const Property* p, float v) {
    if (p && p->pk == PropKind::Float && o->props) std::memcpy(o->props + p->offset, &v, 4);
}
void write_bool(Object* o, const Property* p, bool v) {
    if (p && p->pk == PropKind::Bool && o->props) bool_set(p, o->props + p->offset, v);
}
void set_bool(Object* o, const char* name, bool v) {
    write_bool(o, prop(o, name), v);
}
float get_float(Object* o, const char* name, float fallback = 0.0f) {
    Property* p = prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return fallback;
    float v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
// PlayerWalking's analogue branch sets the requested GroundSpeed cap without
// setting UE's bIsWalking flag. Original London uses its Walk clip at this cap.
void set_float(Object* o, const char* name, float v) {
    if (Property* p = prop(o, name))
        if (p->pk == PropKind::Float && o->props) std::memcpy(o->props + p->offset, &v, 4);
}
int32_t read_int(Object* o, const Property* p) {
    int32_t value = 0;
    if (p && p->pk == PropKind::Int && o->props)
        std::memcpy(&value, o->props + p->offset, sizeof value);
    return value;
}
int32_t get_int(Object* o, const char* name) {
    return read_int(o, prop(o, name));
}
void write_int(Object* o, const Property* p, int32_t value) {
    if (p && p->pk == PropKind::Int && o->props)
        std::memcpy(o->props + p->offset, &value, sizeof value);
}
void set_int(Object* o, const char* name, int32_t value) {
    write_int(o, prop(o, name), value);
}
uint8_t read_byte(Object* o, const Property* p, uint8_t fallback = 0) {
    if (!p || p->pk != PropKind::Byte || !o->props) return fallback;
    return *(o->props + p->offset);
}
uint8_t get_byte(Object* o, const char* name, uint8_t fallback = 0) {
    return read_byte(o, prop(o, name), fallback);
}
Name read_name(Object* object, const Property* p) {
    Name value;
    if (p && p->pk == PropKind::Name && object && object->props)
        std::memcpy(&value, object->props + p->offset, sizeof value);
    return value;
}

Name get_name(Object* o, const char* name) {
    return read_name(o, prop(o, name));
}
void set_name(Object* o, const char* name, Name n) {
    if (Property* p = prop(o, name))
        if (p->pk == PropKind::Name && o->props) std::memcpy(o->props + p->offset, &n, sizeof n);
}
Object* read_object(Object* o, const Property* p) {
    Object* v = nullptr;
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
Object* get_object(Object* o, const char* name) {
    return read_object(o, prop(o, name));
}
void write_object(Object* o, const Property* p, Object* v) {
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        store_reference(o, p->offset, v);
}
void set_object(Object* o, const char* name, Object* v) {
    write_object(o, prop(o, name), v);
}
Vec3 get_vec(Object* o, const char* name) {
    Vec3 v{0, 0, 0};
    Property* p = prop(o, name);
    if (p && p->pk == PropKind::Struct && o->props) {
        Struct* s = prop_struct_type(p);
        if (!s || s->props_size >= int32_t(sizeof v)) std::memcpy(&v, o->props + p->offset, sizeof v);
    }
    return v;
}
ScriptArray* read_array(Object* o, const Property* p) {
    if (!p || p->pk != PropKind::Array || !o->props) return nullptr;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset);
}
// Resolve the kind once against the linked class. Never cache the address
// inside an object: the script can replace its storage or mutate a packed word.
template<PropKind Kind>
struct TickOffset {
    int32_t offset = -1;
    TickOffset() = default;
    TickOffset(const Property* p) {
        if (p && (p->pk == Kind || (Kind == PropKind::Object && p->pk == PropKind::Component)))
            offset = p->offset;
    }
    template<class T> T read(Object* o, T fallback) const {
        if (offset >= 0 && o && o->props) std::memcpy(&fallback, o->props + offset, sizeof(T));
        return fallback;
    }
    template<class T> void write(Object* o, T value) const {
        if (offset >= 0 && o && o->props) std::memcpy(o->props + offset, &value, sizeof(T));
    }
};

struct TickBool : TickOffset<PropKind::Bool> {
    uint32_t mask = 0;
    TickBool() = default;
    TickBool(const Property* p) : TickOffset(p), mask(p ? p->bool_mask : 0) {}
};

bool read_bool(Object* o, TickBool p, bool fallback = false) {
    if (p.offset < 0 || !o || !o->props) return fallback;
    return (p.read(o, uint32_t{0}) & p.mask) != 0;
}
void write_bool(Object* o, TickBool p, bool value) {
    const auto word = p.read(o, uint32_t{0});
    p.write(o, value ? word | p.mask : word & ~p.mask);
}
float read_float(Object* o, TickOffset<PropKind::Float> p, float fallback = 0.f) {
    return p.read(o, fallback);
}
void write_float(Object* o, TickOffset<PropKind::Float> p, float value) { p.write(o, value); }
int32_t read_int(Object* o, TickOffset<PropKind::Int> p) { return p.read(o, int32_t{0}); }
void write_int(Object* o, TickOffset<PropKind::Int> p, int32_t value) { p.write(o, value); }
Name read_name(Object* o, TickOffset<PropKind::Name> p) { return p.read(o, Name{}); }
Object* read_object(Object* o, TickOffset<PropKind::Object> p) { return p.read<Object*>(o, nullptr); }
void write_object(Object* o, TickOffset<PropKind::Object> p, Object* value) {
    p.write(o, value);
    note_reference(o, value);
}

ScriptArray* get_array(Object* o, const char* name) {
    return read_array(o, prop(o, name));
}
Object* array_object(const ScriptArray* a, int i) {
    if (!a || i < 0 || i >= a->num || !a->data) return nullptr;
    Object* o = nullptr;
    std::memcpy(&o, static_cast<const uint8_t*>(a->data) + size_t(i) * sizeof(Object*), sizeof o);
    return o;
}
template<class T> std::vector<T> plain_array(Object* o, const char* name) {
    std::vector<T> out;
    ScriptArray* a = get_array(o, name);
    if (!a || !a->data) return out;
    out.resize(size_t(std::max(0, a->num)));
    if (a->num > 0) std::memcpy(out.data(), a->data, size_t(a->num) * sizeof(T));
    return out;
}
std::vector<float> float_array(Object* o, const char* name) { return plain_array<float>(o, name); }

}  // namespace

Quat quat_from_rot(const Rot3& r) {
    const UeMath& m = UeMath::get();
    return quat_from_sines({m.sin_u(r.pitch), m.sin_u(r.yaw), m.sin_u(r.roll)}, {m.cos_u(r.pitch), m.cos_u(r.yaw), m.cos_u(r.roll)});
}

Quat quat_from_sines(Vec3 sines, Vec3 cosines) {
    const float sp = sines.x, sy = sines.y, sr = sines.z, cp = cosines.x, cy = cosines.y, cr = cosines.z;
    // FRotationMatrix columns: X forward, Y right, Z up.
    const float m00 = cp * cy, m01 = sr * sp * cy - cr * sy, m02 = -(cr * sp * cy + sr * sy);
    const float m10 = cp * sy, m11 = sr * sp * sy + cr * cy, m12 = cy * sr - cr * sp * sy;
    const float m20 = sp, m21 = -sr * cp, m22 = cr * cp;
    Quat q;
    const float trace = m00 + m11 + m22;
    if (trace > 0.0f) {
        const float s = detmath::sqrt(trace + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (m21 - m12) / s;
        q.y = (m02 - m20) / s;
        q.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        const float s = detmath::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q.w = (m21 - m12) / s;
        q.x = 0.25f * s;
        q.y = (m01 + m10) / s;
        q.z = (m02 + m20) / s;
    } else if (m11 > m22) {
        const float s = detmath::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q.w = (m02 - m20) / s;
        q.x = (m01 + m10) / s;
        q.y = 0.25f * s;
        q.z = (m12 + m21) / s;
    } else {
        const float s = detmath::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q.w = (m10 - m01) / s;
        q.x = (m02 + m20) / s;
        q.y = (m12 + m21) / s;
        q.z = 0.25f * s;
    }
    return quat_normalize(q);
}

Rot3 rot_from_quat(const Quat& q) {
    const Quat n = quat_normalize(q);
    const float x = n.x, y = n.y, z = n.z, w = n.w;
    const float f0 = 1.0f - 2.0f * (y * y + z * z);
    const float f1 = 2.0f * (x * y + z * w);
    const float f2 = 2.0f * (x * z - y * w);
    const float r2 = 2.0f * (y * z + x * w);
    const float u2 = 1.0f - 2.0f * (x * x + y * y);
    const float k = 65535.0f / (2.0f * kPi);
    Rot3 r;
    r.pitch = ue_round(detmath::asin(std::max(-1.0f, std::min(1.0f, f2))) * k);
    r.yaw = ue_round(detmath::atan2(f1, f0) * k);
    r.roll = ue_round(detmath::atan2(-r2, u2) * k);
    return r;
}

namespace {
// --- decoded sequence cache -------------------------------------------------
struct SeqEntry {
    AnimSequence seq;
    std::map<Object*, SeqBinding> bindings;
    Object* startup_mesh = nullptr;
    bool attempted = false;
    bool ok = false;
    std::string error;
};

struct MeshEntry {
    Object* source = nullptr;
    SkelMesh mesh;  // the skeleton; the triangles come with ensure_geometry
    bool attempted = false;
    bool whole = false;  // the triangles were asked for
    bool ok = false;
    std::map<std::string, int> bone_by_name;
    std::string error;
};

struct SocketSkeleton {
    Vec3 origin{};
    Rot3 rotation{};
    std::vector<BoneXform> bind_pose;
    std::map<std::string,size_t> bones;
    struct Socket { size_t bone; BoneXform relative; };
    std::map<std::pair<uint32_t,int32_t>,Socket> sockets;
};

// What the build of a tree asks about each node and depends only on its class.
// The settings of RootRules in a clip node.
struct RootProps {
    Property *from_first = nullptr, *no_turn = nullptr, *no_place = nullptr;
};
enum class Kind;
struct NodeClass {
    // A reference that can lead to another node: at `offset` of the object, or at each of
    // `fields` in the elements of the array there.
    struct Link { int32_t offset, stride; std::vector<int32_t> fields; };
    bool anim = false, kinds = false, bound = false;
    std::vector<Link> links;
    Kind kind{};
    SelectorKind selector{};
    Property *blend_times = nullptr, *blend_time = nullptr, *child2_weight = nullptr,
             *anim_seq_name = nullptr, *root_bone_option = nullptr, *root_rotation_option = nullptr;
    RootProps root;
    std::shared_ptr<const void> tick;  // AnimTreeRuntime::Impl::TickProps
};

// The set that each sequence came with. Every departure reads all of it, so it
// is two lists and not a tree.
class SequenceSets {
public:
    void add(Object* sequence, Object* set) { if (sequences_.insert(sequence)) sets_.push_back(set); }
    Object* of(const Object* sequence) const {
        const size_t at = sequences_.place(sequence);
        return at < sets_.size() ? sets_[at] : nullptr;
    }
    const std::vector<Object*>& sets() const { return sets_; }
    void remove(const ObjectSet& removed) {
        const auto leaves = [&](Object* o) { return removed.count(o) != 0; };
        if (std::none_of(sequences_.begin(), sequences_.end(), leaves) &&
            std::none_of(sets_.begin(), sets_.end(), leaves)) return;
        const SequenceSets before = std::move(*this);
        *this = {};
        size_t at = 0;
        for (Object* sequence : before.sequences_) {
            Object* set = before.sets_[at++];
            if (!leaves(sequence) && !leaves(set)) add(sequence, set);
        }
    }
private:
    ObjectSet sequences_;
    std::vector<Object*> sets_;  // in the order of sequences_
};

// One per Linker, stored on it: the keys are that linker's objects.
struct AnimCache : LinkerExtension {
    Linker* lk = nullptr;
    std::unordered_map<const Class*, NodeClass> node_classes;
    uint64_t node_generation = 0, node_revision = 0;
    Class* anim_node = nullptr;
    bool anim_node_resolved = false;
    std::map<Object*, MeshEntry> meshes;
    std::map<Object*, SocketSkeleton> socket_skeletons;
    std::map<Object*, MeshBox> mesh_boxes;
    std::map<Object*, SeqEntry> sequences;
    DecodeReader ahead;  // clips and meshes on their way into the two maps
    std::map<Object*, std::vector<std::string>> set_bones;
    SequenceSets seq_set;
    bool measure_deferred_decodes = false;
    AnimAssetDecodeSample largest_deferred_sequence;
    AnimAssetDecodeSample largest_deferred_mesh;
    PoseWork pose_work;
    MeFaces faces;
    struct {
        std::vector<int> masks;
        struct Sum { Vec3 delta{}; float yaw = 0.f, weight = 0.f; };
        std::vector<Sum> sums;
    } planning;
    // Empty between ticks, including on nested world callbacks.
    std::vector<Object*> seen_components;
    bool preloaded = false;
};

AnimCache& cache(Linker& lk) {
    auto& slot = lk.animation_cache();
    if (!slot) {
        auto created = std::make_unique<AnimCache>();
        created->lk = &lk;
        slot = std::move(created);
    }
    return static_cast<AnimCache&>(*slot);
}

const AnimCache* find_cache(const Linker& lk) {
    return static_cast<const AnimCache*>(lk.animation_cache());
}

// Never destroyed: a static fixture World can outlive function statics and
// still detach at process exit.
std::vector<World*>& live_worlds() {
    static std::vector<World*>& worlds = *new std::vector<World*>;
    return worlds;
}

AnimFrameObserver& frame_observer() {
    static AnimFrameObserver observer;
    return observer;
}
bool& trace_want_pose() {
    static bool v = false;
    return v;
}
int& trace_every() {
    static int v = 10;
    return v;
}
bool& trace_in_place() {
    static bool v = false;
    return v;
}
bool& speed_rate_enabled() {
    static bool v = true;
    return v;
}

// --- tree collection --------------------------------------------------------
Class* anim_node_class(AnimCache& c) {
    if (!c.anim_node_resolved) {
        c.anim_node_resolved = true;
        c.anim_node = c.lk->find_class("Engine.AnimNode");
    }
    return c.anim_node;
}
bool is_anim_object(AnimCache& c, Object* o) {
    if (!o || !o->cls) return false;
    if (Class* base = anim_node_class(c))
        if (o->is_a(base)) return true;
    if (c.lk->profile() == GameProfile::MirrorsEdge)
        return o->is_a(c.lk->find_class("Engine.SkelControlBase"));
    const std::string cn = names().str(o->cls->name);
    return cn.compare(0, 4, "Skel") == 0;
}

// The former walk, for a comparison.
void collect_nodes_by_name(AnimCache& c, Object* root, std::vector<Object*>* out) {
    out->clear();
    if (!root) return;
    static const uint32_t object_scope = names().intern("Object");
    const Name component_backlink = names().make("SkelComponent");
    const Name aim_source = names().make("TemplateNode");  // of World::aim_poses, in the template
    std::vector<Object*> stack{root};
    std::set<Object*> seen;
    while (!stack.empty()) {
        Object* o = stack.back();
        stack.pop_back();
        if (!o || seen.count(o)) continue;
        seen.insert(o);
        out->push_back(o);
        if (!o->props || !o->cls) continue;
        auto enqueue = [&](Object* x) {
            if (x && is_anim_object(c, x) && !seen.count(x)) stack.push_back(x);
        };
        for (Property* p : o->cls->all_props) {
            if (!p || p->name == component_backlink || p->name == aim_source) continue;
            // Core.Object's ObjectArchetype and Outer lead out of this tree:
            // an instanced root's archetype is the cooked template, whose
            // nodes another spawn's runtime may already reference.
            if (p->outer && p->outer->kind == ObjKind::Class && p->outer->name.index == object_scope) continue;
            const uint8_t* v = o->props + p->offset;
            if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
                Object* x = nullptr;
                std::memcpy(&x, v, sizeof x);
                enqueue(x);
            } else if (p->pk == PropKind::Array) {
                Property* inner = prop_inner(p);
                auto* a = reinterpret_cast<const ScriptArray*>(v);
                if (!inner || !a || !a->data) continue;
                const int32_t stride = prop_element_stride(inner);
                if (stride <= 0) continue;
                if (inner->pk == PropKind::Object || inner->pk == PropKind::Component) {
                    for (int32_t i = 0; i < a->num; ++i) {
                        Object* x = nullptr;
                        std::memcpy(&x,
                                    static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride),
                                    sizeof x);
                        enqueue(x);
                    }
                } else if (inner->pk == PropKind::Struct) {
                    Struct* ss = prop_struct_type(inner);
                    if (!ss) continue;
                    for (int32_t i = 0; i < a->num; ++i) {
                        const uint8_t* e =
                            static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
                        for (Property* q : ss->all_props) {
                            if (!q || (q->pk != PropKind::Object && q->pk != PropKind::Component))
                                continue;
                            Object* x = nullptr;
                            std::memcpy(&x, e + q->offset, sizeof x);
                            enqueue(x);
                        }
                    }
                }
            }
        }
    }
}

// The row of the class of `o`, made at its first node.
NodeClass& node_class(AnimCache& c, Object* o) {
    // A row holds facts of one class. A level that arrives or leaves changes none of them, unless classes leave with it.
    const uint64_t generation = node_rows_slow ? linker_generation() : class_generation();
    const uint64_t revision = node_rows_slow ? c.lk->binding_revision() : 0;
    if (c.node_generation != generation || c.node_revision != revision) {
        c.node_classes.clear();
        c.node_generation = generation;
        c.node_revision = revision;
    }
    const auto [it, fresh] = c.node_classes.try_emplace(o->cls);
    NodeClass& row = it->second;
    if (!fresh) return row;
    row.anim = is_anim_object(c, o);
    const auto reference = [](const Property* p) {
        return p && (p->pk == PropKind::Object || p->pk == PropKind::Component);
    };
    static const uint32_t object_scope = names().intern("Object");
    const Name component_backlink = names().make("SkelComponent");
    const Name aim_source = names().make("TemplateNode");  // of World::aim_poses, in the template
    for (const Property* p : o->cls->all_props) {
        if (!p || p->name == component_backlink || p->name == aim_source) continue;
        // Core.Object's ObjectArchetype and Outer lead out of this tree:
        // an instanced root's archetype is the cooked template, whose
        // nodes another spawn's runtime may already reference.
        if (p->outer && p->outer->kind == ObjKind::Class && p->outer->name.index == object_scope) continue;
        if (reference(p)) {
            row.links.push_back({p->offset, 0, {}});
        } else if (p->pk == PropKind::Array) {
            Property* inner = prop_inner(p);
            NodeClass::Link link{p->offset, inner ? prop_element_stride(inner) : 0, {}};
            if (link.stride <= 0) continue;
            if (reference(inner)) link.fields.push_back(0);
            else if (Struct* type = inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr)
                for (const Property* q : type->all_props)
                    if (reference(q)) link.fields.push_back(q->offset);
            if (!link.fields.empty()) row.links.push_back(std::move(link));
        }
    }
    return row;
}

void collect_nodes_by_class(AnimCache& c, Object* root, std::vector<Object*>* out) {
    out->clear();
    if (!root) return;
    std::vector<Object*> stack{root};
    std::unordered_set<Object*> seen;
    while (!stack.empty()) {
        Object* o = stack.back();
        stack.pop_back();
        if (!seen.insert(o).second) continue;
        out->push_back(o);
        if (!o->props || !o->cls) continue;
        const auto enqueue = [&](const uint8_t* at) {
            Object* x = nullptr;
            std::memcpy(&x, at, sizeof x);
            if (x && x->cls && !seen.count(x) && node_class(c, x).anim) stack.push_back(x);
        };
        for (const auto& link : node_class(c, o).links) {
            const uint8_t* v = o->props + link.offset;
            if (!link.stride) {
                enqueue(v);
                continue;
            }
            const auto* a = reinterpret_cast<const ScriptArray*>(v);
            const auto* data = static_cast<const uint8_t*>(a->data);
            for (int32_t i = 0; data && i < a->num; ++i, data += link.stride)
                for (const int32_t field : link.fields) enqueue(data + field);
        }
    }
}

void collect_nodes(AnimCache& c, Object* root, std::vector<Object*>* out) {
    if (nodes_slow) return collect_nodes_by_name(c, root, out);
    collect_nodes_by_class(c, root, out);
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_CHECK_NODES") != nullptr;
    if (!check) return;
    std::vector<Object*> expected;
    collect_nodes_by_name(c, root, &expected);
    std::fprintf(stderr, "ME_CHECK_NODES nodes=%u same=%d\n", unsigned(out->size()), int(*out == expected));
    if (*out != expected) std::abort();
#endif
}

void read_children(Object* node, std::vector<Object*>* children, std::vector<float>* weights) {
    children->clear();
    weights->clear();
    Property* p = prop(node, "Children");
    if (!p || p->pk != PropKind::Array || !node->props) return;
    Property* inner = prop_inner(p);
    Struct* ss = prop_struct_type(inner);
    auto* a = reinterpret_cast<ScriptArray*>(node->props + p->offset);
    if (!ss || !a || !a->data) return;
    const int32_t stride = prop_element_stride(inner);
    if (stride <= 0) return;
    Property* anim = ss->find_prop(names().make("Anim"));
    Property* weight = ss->find_prop(names().make("Weight"));
    for (int32_t i = 0; i < a->num; ++i) {
        const uint8_t* e = static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
        Object* child = nullptr;
        if (anim) std::memcpy(&child, e + anim->offset, sizeof child);
        float w = 0.0f;
        if (weight) std::memcpy(&w, e + weight->offset, 4);
        children->push_back(child);
        weights->push_back(w);
    }
}

bool class_is(Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const Name want = names().make(name);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}
bool class_name_has(Object* o, const char* part) {
    if (!o || !o->cls) return false;
    const auto name = o->cls->name;
    if (!name.number && name.index < names().size())
        return names().view(name.index).find(part) != std::string_view::npos;
    return names().str(name).find(part) != std::string::npos;
}

// --- mesh/sequence lookup ---------------------------------------------------
template<class Decode>
bool decode_native_asset(const AnimCache& c, Object& object, std::string& error,
                         AnimAssetDecodeSample& largest, Decode decode) {
    size_t cooked_bytes = 0;
    if (object.package && object.package->released()) {
        if (object.export_index < 0 ||
            !object.package->retained_native_export_bytes(size_t(object.export_index))) {
            if (error.empty()) error = "native export was not retained before package release";
            if (object.export_index >= 0)
                object.package->report_native_export_error(size_t(object.export_index), error.c_str());
            return false;
        }
        cooked_bytes = size_t(object.package->exports()[size_t(object.export_index)].serial_size);
    }
    const bool measure = c.measure_deferred_decodes && cooked_bytes != 0 &&
                         cooked_bytes >= largest.cooked_bytes;
    const auto start = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const bool ok = decode();
    if (ok && measure) {
        const auto duration = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start);
        largest = {object.path(), cooked_bytes, duration.count()};
    }
    if (!ok && cooked_bytes)
        object.package->report_native_export_error(size_t(object.export_index), error.c_str());
    return ok;
}

// What the reader decoded, if all that it was told is still true. The result is that of `load`, bit for bit.
// Else nothing, and the kept bytes are there for `load`.
template<class Asset, class Load>
bool take_decoded(AnimCache& c, Object& object, Asset DecodeOutput::*part, Asset& asset, Load load) {
    auto decoded = c.ahead.take(&object);
    if (!decoded || !decoded->ok) return false;
    auto& result = (*decoded).*part;
    if constexpr (std::is_same_v<Asset, AnimSequence>) {
        AnimSequenceSource now;
        if (!describe_anim_sequence(&object, &now, nullptr) || !same_anim_description(now, decoded->clip_source))
            return false;
    } else if (!name_skeletal_mesh(*c.lk, &object, &result)) return false;
    if (decode_ahead_check) {
        std::string error;
        if (!load(&asset, &error) || !same_decode(asset, result))
            throw std::logic_error("not the decode of the game thread: " + object.path());
    }
    asset = std::move(result);
    object.package->drop_native_export(size_t(object.export_index));
    return true;
}

// A pose needs the skeleton, which stands at the start of the mesh. The other games build what they draw from the
// triangles of this mesh.
bool tree_reads_whole_mesh(const AnimCache& c) {
    return full_skel_mesh || c.lk->profile() != GameProfile::MirrorsEdge;
}

bool ensure_mesh(AnimCache& c, Object* mesh_object, MeshEntry** out) {
    auto& e = c.meshes[mesh_object];
    if (!e.attempted && mesh_object) {
        e.source = mesh_object;
        e.attempted = true;
        e.whole = tree_reads_whole_mesh(c);
        const auto load = [&](SkelMesh* mesh, std::string* error) {
            return e.whole ? load_skeletal_mesh(*c.lk, mesh_object, mesh, error)
                           : load_skeletal_bind_pose(*c.lk, mesh_object, mesh, error);
        };
        e.ok = (e.whole && take_decoded(c, *mesh_object, &DecodeOutput::mesh, e.mesh, load)) ||
               decode_native_asset(c, *mesh_object, e.error, c.largest_deferred_mesh,
                                   [&] { return load(&e.mesh, &e.error); });
        // The kept bytes have the triangles of all levels of detail, more than the decoded mesh. Play has read
        // all that it wants of them.
        if (e.ok && !e.whole) mesh_object->package->drop_native_export(size_t(mesh_object->export_index));
        for (size_t i = 0; i < e.mesh.bones.size(); ++i)
            e.bone_by_name.emplace(e.mesh.bones[i].name, int(i));
    }
    *out = &e;
    return e.ok;
}

// Reads the triangles of a mesh whose skeleton is there. The skeleton stays where it is: poses point to it.
bool ensure_geometry(AnimCache& c, MeshEntry& e) {
    if (e.whole || !e.ok) return e.ok && !e.mesh.vertices.empty();
    e.whole = true;
    SkelMesh whole;
    std::string error;
    if (!decode_native_asset(c, *e.source, error, c.largest_deferred_mesh,
                             [&] { return load_skeletal_mesh(*c.lk, e.source, &whole, &error); })) return false;
    std::swap(whole.bones, e.mesh.bones);
    std::swap(whole.materials, e.mesh.materials);
    std::swap(whole.bone_triangles, e.mesh.bone_triangles);
    e.mesh = std::move(whole);
    return true;
}

bool ensure_set_bones(AnimCache& c, Object* set, std::vector<std::string>** out) {
    auto it = c.set_bones.find(set);
    if (it == c.set_bones.end()) {
        std::vector<std::string> bones;
        ScriptArray* arr = get_array(set, "TrackBoneNames");
        if (arr && arr->data)
            for (int32_t i = 0; i < arr->num; ++i) {
                Name n;
                std::memcpy(&n, static_cast<uint8_t*>(arr->data) + size_t(i) * sizeof(Name),
                            sizeof n);
                bones.push_back(names().str(n));
            }
        it = c.set_bones.emplace(set, std::move(bones)).first;
    }
    *out = &it->second;
    return true;
}

void build_seq_associations(AnimCache& c, Object* component) {
    ScriptArray* sets = get_array(component, "AnimSets");
    if (!sets || !sets->data) return;
    for (int32_t i = 0; i < sets->num; ++i) {
        Object* set = array_object(sets, i);
        if (!set) continue;
        ScriptArray* seqs = get_array(set, "Sequences");
        if (!seqs || !seqs->data) continue;
        for (int32_t k = 0; k < seqs->num; ++k) {
            Object* seq = array_object(seqs, k);
            if (seq) c.seq_set.add(seq, set);
        }
    }
}

SeqEntry& decode_sequence(AnimCache& c, Object* object) {
    auto it = c.sequences.try_emplace(object).first;
    SeqEntry& entry = it->second;
    if (!entry.attempted && object) {
        entry.attempted = true;
        const auto load = [&](AnimSequence* clip, std::string* error) { return load_anim_sequence(object, clip, error); };
        entry.ok = take_decoded(c, *object, &DecodeOutput::clip, entry.seq, load) ||
                   decode_native_asset(c, *object, entry.error, c.largest_deferred_sequence,
                                       [&] { return load(&entry.seq, &entry.error); });
    }
    return entry;
}

bool ensure_sequence(AnimCache& c, Object* seq_object, Object* set_hint, MeshEntry* mesh,
                     SeqBinding** out, World* world = nullptr) {
    auto& asset = decode_sequence(c, seq_object);
    if (!asset.ok) {
        *out = nullptr;
        if (world && seq_object && (!seq_object->package || !seq_object->package->released()))
            world->note_once("animtree: sequence decode failed for " + seq_object->path() +
                                    ": " + asset.error);
        return false;
    }
    const bool pc = c.lk->profile() == GameProfile::MirrorsEdge;
    if (asset.startup_mesh && (!pc || !mesh)) ensure_mesh(c, asset.startup_mesh, &mesh);
    Object* key = pc && mesh ? mesh->source : nullptr;
    auto [binding, inserted] = asset.bindings.try_emplace(key, asset.seq);
    auto& e = binding->second;
    *out = &e;
    if (!inserted) return true;
    Object* set = set_hint;
    if (!set) set = c.seq_set.of(seq_object);
    if (set && mesh) {
        std::vector<std::string>* bones = nullptr;
        ensure_set_bones(c, set, &bones);
        e.tracks_of_bone.resize(mesh->mesh.bones.size());
        e.every_weapon = pc && get_bool(set, "bIsCommonAnimSet");
        for (size_t t = 0; t < bones->size() && t < e.seq.tracks.size(); ++t) {
            auto bit = mesh->bone_by_name.find((*bones)[t]);
            if (bit == mesh->bone_by_name.end()) continue;
            e.tracks_of_bone[size_t(bit->second)].push_back(int(t));
        }
        e.bone_track_offsets.assign(e.tracks_of_bone.size() + 1, 0);
        for (size_t b = 0; b < e.tracks_of_bone.size(); ++b)
            e.bone_track_offsets[b + 1] = e.bone_track_offsets[b] + int(e.tracks_of_bone[b].size());
        e.bone_tracks.reserve(size_t(e.bone_track_offsets.back()));
        for (const auto& tracks : e.tracks_of_bone)
            e.bone_tracks.insert(e.bone_tracks.end(), tracks.begin(), tracks.end());
        // The locomotion root's translation track is the clip's baked
        // travel. Alice's is Bip01 (a child of the skeleton's Root bone);
        // fall back to the largest travel on any other bone for another
        // rig.
        auto travel_of = [&](size_t b) {
            float travel = 0.0f;
            for (int t : e.tracks_of_bone[b]) {
                if (t < 0 || size_t(t) >= e.seq.tracks.size()) continue;
                travel = std::max(travel, animtree_loop_travel(e.seq.tracks[size_t(t)].pos));
            }
            return travel;
        };
        int pelvis = -1;
        for (size_t b = 0; b < mesh->mesh.bones.size(); ++b)
            if (same_name(mesh->mesh.bones[b].name, "Bip01")) pelvis = int(b);
        if (pelvis >= 0 && size_t(pelvis) < e.tracks_of_bone.size())
            e.root_travel = travel_of(size_t(pelvis));
        if (e.root_travel <= 0.0f) {
            for (size_t b = 0; b < e.tracks_of_bone.size(); ++b)
                e.root_travel = std::max(e.root_travel, travel_of(b));
        }
    }
    return true;
}

// A script can replace a controller, move or clip with another subclass.
// One binding per field avoids collisions in the general literal cache.
struct ClassField {
    Class* cls = nullptr;
    Property* field = nullptr;
    Property* resolve(Object* object, const char* name) {
        if (!object || !object->cls) return nullptr;
        if (cls != object->cls) {
            cls = object->cls;
            field = prop(object, name);
        }
        return field;
    }
};

// A missing clip can become available without a SetAnim call. Keep the
// live reverse search, but reuse the layout while scanning like classes.
struct SequenceLookup {
    Property* sets = nullptr;
    ClassField sequences, name;
};

Object* find_sequence_object(Object* component, Name sequence_name, AnimCache* runtime = nullptr,
                             SequenceLookup* lookup = nullptr) {
    // USkeletalMeshComponent::FindAnimSequence (ME PC 0xd19fe0) tests
    // AnimSets from Num-1 down to zero. Weapon and level sets appended by
    // script override the common clips installed on the pawn at startup.
    const bool pc = runtime && runtime->lk->profile() == GameProfile::MirrorsEdge;
    if (pc && sequence_name.none()) return nullptr;
    ScriptArray* sets = lookup ? read_array(component, lookup->sets) : get_array(component, "AnimSets");
    if (!sets || !sets->data) return nullptr;
    for (int32_t i = 0; i < sets->num; ++i) {
        Object* set = array_object(sets, pc ? sets->num - 1 - i : i);
        ScriptArray* seqs = lookup ? read_array(set, lookup->sequences.resolve(set, "Sequences")) :
            get_array(set, "Sequences");
        if (!seqs || !seqs->data) continue;
        for (int32_t k = 0; k < seqs->num; ++k) {
            Object* seq = array_object(seqs, k);
            if (!seq) continue;
            const Name name = lookup ? read_name(seq, lookup->name.resolve(seq, "SequenceName")) :
                get_name(seq, "SequenceName");
            if (name != sequence_name) continue;
            // These sets can arrive after build_seq_associations. Preserve
            // the selected set's TrackBoneNames for the first pose decode.
            if (pc) runtime->seq_set.add(seq, set);
            return seq;
        }
    }
    return nullptr;
}

// --- node kinds -------------------------------------------------------------
enum class Kind {
    Tree,
    Sequence,
    Directional,
    BlendList,
    PerBone,
    Crossfade,
    IgnoreTransforms,
    Additive,
    Blend,
    ScaleRate,
    Random,
    Slot,
    Synch,
    SkelControl,
    AimOffset,
    Other,
};

Kind kind_of(Object* node) {
    if (!node || !node->cls) return Kind::Other;
    const std::string cn = names().str(node->cls->name);
    if (cn == "AnimTree") return Kind::Tree;
    if (cn.compare(0, 4, "Skel") == 0) return Kind::SkelControl;
    if (class_name_has(node, "BlendAnimsByDir") ||
        class_name_has(node, "AnimNodeSequenceBlendBase"))
        return Kind::Directional;
    if (class_name_has(node, "BlendPerBone") || class_name_has(node, "BlendTwo"))
        return Kind::PerBone;
    if (cn == "AnimNodeCrossfader") return Kind::Crossfade;
    if (cn == "TdAnimNodeIgnoreTransforms") return Kind::IgnoreTransforms;
    if (class_name_has(node, "AdditiveBlending")) return Kind::Additive;
    if (class_name_has(node, "ScaleRateBySpeed")) return Kind::ScaleRate;
    if (class_name_has(node, "Random")) return Kind::Random;
    if (class_name_has(node, "AnimNodeSlot")) return Kind::Slot;
    if (class_is(node, "Engine.AnimNodeSynch") || class_name_has(node, "AnimNodeSynch"))
        return Kind::Synch;
    if (class_name_has(node, "BlendBy") || class_name_has(node, "AnimNodeBlendList") ||
        class_name_has(node, "IsInLondon") || class_name_has(node, "IsShrunk") ||
        class_name_has(node, "IsClockBombCountingDown") || class_name_has(node, "IsShieldBlocking") ||
        class_name_has(node, "IsTeapotCharging") || cn.compare(0, 2, "Is") == 0)
        return Kind::BlendList;
    if (class_is(node, "Engine.AnimNodeSequence") || class_name_has(node, "Sequence"))
        return Kind::Sequence;
    if (class_is(node, "Engine.AnimTree")) return Kind::Tree;
    return Kind::Other;
}

// The two weights of a UAnimNodeBlend while no blend runs (0x00CEE0D0). The first is what the second leaves.
void share_two(Object* node, AnimBlendState& blend) {
    if (blend.child_count != 2) return;
    const float second = get_float(node, "Child2Weight");
    blend.target = second > 0.5f;
    blend.weight = {1.0f - second, second};
}

const char* movement_name(int state) {
    static const char* names_by_state[] = {"Idle", "Walk", "Run", "Sprint",
                                           "Rotate", "Brake", "CommLink", "Swim"};
    if (state >= 0 && state < 8) return names_by_state[state];
    return "?";
}

bool is_component_object(Object* o) {
    return o && o->cls && (class_is(o, "Engine.SkeletalMeshComponent") ||
                           class_name_has(o, "SkeletalMeshComponent"));
}

Object* find_owner(World& world, Object* component) {
    Object* owner = get_object(component, "Owner");
    if (owner) return owner;
    for (Object* a : world.actors()) {
        if (!world.is_live(a) || !a->props) continue;
        if (get_object(a, "Mesh") == component) return a;
    }
    return nullptr;
}

#if ME_HOST_CHECKS
// ME_CHECK_POSE_CHAIN: each pose of a plan against the pose built at once from
// the live tree at the moment of the plan, byte by byte.
struct PoseChainCheck {
    bool on = std::getenv("ME_CHECK_POSE_CHAIN") != nullptr;
    unsigned long long plans = 0, roots = 0, bones = 0, wrong = 0;
    void bone(const BoneXform& whole, const BoneXform& alone) {
        ++bones;
        wrong += std::memcmp(&whole, &alone, sizeof whole) != 0;
    }
    ~PoseChainCheck() {
        if (plans) std::fprintf(stderr, "ME_CHECK_POSE_CHAIN plans=%u bones=%u wrong=%u wrong_roots=%u\n",
                                unsigned(plans), unsigned(bones), unsigned(wrong), unsigned(roots));
    }
} pose_chain_check;
#endif

// Keep only enough accumulators for the poses actually visited. Pointees
// must stay stable when a recursive mask needs another input.
struct PoseScratch {
    std::vector<std::unique_ptr<PoseAcc>> poses;
    static constexpr int unused = -1;
    static constexpr int evaluating = -2;
    std::vector<int> masks;
    size_t used = 0;

    PoseAcc& acquire(size_t bones) {
        if (used == poses.size()) poses.push_back(std::make_unique<PoseAcc>());
        auto& pose = *poses[used++];
        pose.reset(bones);
        return pose;
    }
};

}  // namespace

// --- pure blend/sequence state ---------------------------------------------
bool anim_notify_fires(float key, float from, float to, float length, bool looping) {
    if (looping && to < from) return key >= from || key < to;  // wrapped advance
    if (!(to > from)) return false;
    return key >= from && (key < to || (!looping && to >= length && key <= to));
}

float animtree_loop_travel(const std::vector<Vec3>& keys) {
    if (keys.size() < 2) return 0.0f;
    const float dx = keys.back().x - keys.front().x;
    const float dy = keys.back().y - keys.front().y;
    return detmath::sqrt(dx * dx + dy * dy);
}

float animtree_sequence_rate(float node_rate, float rate_scale, float /*root_travel*/,
                             float /*length*/, float /*ground_speed*/, bool /*scale_by_speed*/,
                             bool* scaled) {
    // SUB_82470458 multiplies node Rate, sequence RateScale and component
    // GlobalAnimRateScale. Ground velocity is used only by explicit cooked
    // AnimNodeScaleRateBySpeed nodes, handled separately in advance_sequences.
    if (scaled) *scaled = false;
    return node_rate * rate_scale;
}

void AnimBlendState::reset(int children, int active) {
    child_count = children;
    weight.assign(size_t(std::max(0, children)), 0.0f);
    from.assign(size_t(std::max(0, children)), 0.0f);
    target = (active >= 0 && active < children) ? active : 0;
    if (child_count > 0) weight[size_t(target)] = 1.0f;
    blend_time = 0.0f;
    blend_left = 0.0f;
}

void AnimBlendState::set_target(int index, float seconds) {
    if (index < 0 || index >= child_count) return;
    if (index == target) return;
    from = weight;
    target = index;
    blend_time = seconds > 0.0f ? seconds : 0.0f;
    blend_left = blend_time;
    if (blend_time <= 0.0f) {
        std::fill(weight.begin(), weight.end(), 0.0f);
        weight[size_t(target)] = 1.0f;
        blend_left = 0.0f;
    }
}

void AnimBlendState::tick(float dt) {
    if (blend_left <= 0.0f) return;
    blend_left = std::max(0.0f, blend_left - dt);
    const float alpha =
        blend_time > 0.0f ? std::min(1.0f, 1.0f - blend_left / blend_time) : 1.0f;
    for (int i = 0; i < child_count; ++i) {
        const float desired = i == target ? 1.0f : 0.0f;
        weight[size_t(i)] = from[size_t(i)] + (desired - from[size_t(i)]) * alpha;
    }
    if (blend_left <= 0.0f) weight[size_t(target)] = 1.0f;
}

float AnimBlendState::weight_of(int index) const {
    if (index < 0 || index >= child_count) return 0.0f;
    return weight[size_t(index)];
}

bool AnimSequenceState::tick(float dt, float global_rate) {
    prev_time = time;
    if (!playing || length <= 1e-6f || rate == 0.0f) return false;
    time += dt * rate * global_rate;
    if (looping) {
        time = detmath::fmod(time, length);
        if (time < 0.0f) time += length;
        return false;
    }
    if (time >= length) {
        time = length;
        playing = false;
        return true;
    }
    if (time <= 0.0f) {
        time = 0.0f;
        playing = false;
        return true;
    }
    return false;
}

void AnimSequenceState::play(bool loop, float in_rate, float start_time) {
    looping = loop;
    if (in_rate != 0.0f) rate = in_rate;
    time = std::max(0.0f, std::min(start_time, length));
    prev_time = time;
    playing = true;
}

void AnimSequenceState::stop() {
    playing = false;
    time = 0.0f;
    prev_time = 0.0f;
}

void AnimSequenceState::set_position(float t) {
    if (length <= 0.0f) {
        time = 0.0f;
        return;
    }
    if (looping) {
        time = detmath::fmod(t, length);
        if (time < 0.0f) time += length;
    } else {
        time = std::max(0.0f, std::min(t, length));
    }
    prev_time = time;
}

// --- runtime ----------------------------------------------------------------
enum class SelectorKind : uint8_t {
    Script,
    Movement,
    WeaponType,
    Stance,
    ClockBomb,
    ShieldBlock,
    InLondon,
    Shrunk,
    TeapotCharging,
    Slide,
    Float,
    TdMovement,
    TdWalking,
    TdWeapon,
    TdWeaponType,
    TdAgainstWall,
    TdDirSwitch,
    TdDirectional,
    TdClimb,
    TdBalanceWalk,
    TdBalanceBlend,
    TdSpeed,
    Speed,
    TdCinematic,
    TdInCover,
    TdMeleeIdle,
    TdAiAnimation,
    TdAimNode,
    TdCoverDirection,
    TdCoverState,
    TdCoverType,
    TdAimMode,
    TdLedgeWalk,
    TdGrabTransfer,
    TdGrabbing,
    TdGrabSlope,
    TdSwing,
    TdCustomBlend,
};

SelectorKind selector_kind_of(Object* node) {
    if (!node || !node->cls) return SelectorKind::Script;
    const std::string cn = names().str(node->cls->name);
    if (cn == "TdAnimNodeIsInCoverSwitch") return SelectorKind::TdInCover;
    if (cn == "TdAnimNodeIdleAnimationSwitch") return SelectorKind::TdMeleeIdle;
    if (cn == "TdAnimNodeAiAnimationState") return SelectorKind::TdAiAnimation;
    if (cn == "TdAnimNodeAimNodeState") return SelectorKind::TdAimNode;
    if (cn == "TdAnimNodeCoverDirection") return SelectorKind::TdCoverDirection;
    if (cn == "TdAnimNodeCoverState") return SelectorKind::TdCoverState;
    if (cn == "TdAnimNodeCoverType") return SelectorKind::TdCoverType;
    if (cn == "TdAnimNodeMovementState") return SelectorKind::TdMovement;
    if (cn == "TdAnimNodeWalkingState") return SelectorKind::TdWalking;
    if (cn == "TdAnimNodeWeaponState") return SelectorKind::TdWeapon;
    if (cn == "TdAnimNodeWeaponTypeState") return SelectorKind::TdWeaponType;
    if (cn == "TdAnimNodeAgainstWallState") return SelectorKind::TdAgainstWall;
    if (cn == "TdAnimNodeDirSwitch") return SelectorKind::TdDirSwitch;
    if (cn == "TdAnimNodeBlendDirectional") return SelectorKind::TdDirectional;
    if (cn == "TdAnimNodeClimb") return SelectorKind::TdClimb;
    if (cn == "TdAnimNodeBalanceWalk") return SelectorKind::TdBalanceWalk;
    if (cn == "TdAnimNodeBalanceBlend") return SelectorKind::TdBalanceBlend;
    if (cn == "TdAnimNodeBlendBySpeed") return SelectorKind::TdSpeed;
    if (cn == "AnimNodeBlendBySpeed") return SelectorKind::Speed;
    if (cn == "TdAnimNodeCinematicSwitch") return SelectorKind::TdCinematic;
    if (cn == "TdAnimNodeAimState") return SelectorKind::TdAimMode;
    if (cn == "TdAnimNodeLedgeWalk") return SelectorKind::TdLedgeWalk;
    if (cn == "TdAnimNodeGrabTransfer") return SelectorKind::TdGrabTransfer;
    if (cn == "TdAnimNodeGrabbing") return SelectorKind::TdGrabbing;
    if (cn == "TdAnimNodeGrabSlope") return SelectorKind::TdGrabSlope;
    if (cn == "TdAnimNodeSwing") return SelectorKind::TdSwing;
    if (cn == "TdAnimNodeCustomBlend") return SelectorKind::TdCustomBlend;
    if (cn.find("BlendByMovement") != std::string::npos) return SelectorKind::Movement;
    if (cn.find("BlendByAliceWeaponType") != std::string::npos) return SelectorKind::WeaponType;
    if (cn.find("BlendByStance") != std::string::npos) return SelectorKind::Stance;
    if (cn.find("IsClockBombCountingDown") != std::string::npos) return SelectorKind::ClockBomb;
    if (cn.find("IsShieldBlocking") != std::string::npos) return SelectorKind::ShieldBlock;
    if (cn.find("IsInLondon") != std::string::npos) return SelectorKind::InLondon;
    if (cn.find("IsShrunk") != std::string::npos) return SelectorKind::Shrunk;
    if (cn.find("IsTeapotCharging") != std::string::npos) return SelectorKind::TeapotCharging;
    if (cn.find("BlendBySlide") != std::string::npos) return SelectorKind::Slide;
    if (cn.find("BlendByFloat") != std::string::npos) return SelectorKind::Float;
    return SelectorKind::Script;
}

struct AnimTreeRuntime::Impl {
    World* world = nullptr;
    AnimCache* anim_cache = nullptr;
    Object* component = nullptr;
    Object* owner = nullptr;
    Object* mesh_object = nullptr;
    Property* bot_mesh_prop = nullptr;
    std::vector<BoneXform> query_pose;
    Object* tree_root = nullptr;
    MeshEntry* mesh_entry = nullptr;
    // The bones that find_bone_index() looked for in this mesh, -1 for one that it does not have.
    mutable std::vector<std::pair<Name, int>> asked_bones;
    MeshEntry* alternate_reference = nullptr;
    Quat mesh_to_comp{0, 0, 0, 1};
    Quat comp_to_mesh{0, 0, 0, 1};
    const SkelMesh& reference_mesh() const { return (alternate_reference ? alternate_reference : mesh_entry)->mesh; }
    const BoneXform& reference(size_t index) const { return reference_mesh().bones[index].ref; }
    std::vector<Object*> nodes;
    mutable std::vector<Object*> slot_nodes;
    mutable bool slots_listed = false;
    std::vector<Object*> cooked_bound_nodes;
    bool cooked_component_owner = false;
    bool td_player = false;
    bool td_bot = false;
    bool new_poses = true;  // see old_poses
    std::unique_ptr<MeRagdoll> ragdoll;
    struct Push { Name bone; Vec3 point, impulse; bool velocity_change; };
    std::vector<Push> pushes;           // of this tick
    bool bodies_held = true;            // the bodies that are not in the list
    std::vector<Name> bodies_apart;     // the list: the opposite
    bool td_pawn_slots() const { return td_player || td_bot; }
    bool pose_pending = false;
    // The waiting pose and the local transforms it has given so far.
    PosePlan plan;
    bool planned = false;
    BoneSet part_known;
    std::vector<BoneXform> part;
#if ME_HOST_CHECKS
    std::vector<BoneXform> checked;  // ME_CHECK_POSE_CHAIN: the same pose built at once
#endif
    float bind_reach = -1.f, sampled_reach = -1.f;
    // AnimTreeRuntime::body_ball of the present pose, in the component's space.
    uint32_t ball_bodies = 0;
    Vec3 ball_centre{};
    float ball_reach = 0.f;
    bool convex_masks = true;
    int playback_yaw = 0;
    struct {
        float right = 0.f, ahead = 1.f;
        bool forward = true;
    } td_direction;
    // Dense runtime view of the collected graph. The object-to-index map is
    // needed for external objects and changed links. The regular tick walks
    // precomputed indices, including for shared children.
    std::unordered_map<Object*, int> node_indices;
    std::vector<Kind> kinds;
    std::vector<std::vector<Object*>> children;
    std::vector<std::vector<int>> child_indices;
    std::vector<SelectorKind> selector_kinds;
    // Only metadata is immutable. Script can change flags, times, group
    // membership and even array storage during a tick. Bind by concrete
    // class once, then use the indexed pointer (stable across rehashes).
    struct TickProps {
        // Common tick prefix (40 bytes), then sequence clocks. Keep array
        // metadata for the element type and stride, not the live array data.
        TickOffset<PropKind::Float> weight;
        TickBool just_relevant, skip_zero, relevant, tick_paused;
        TickOffset<PropKind::Int> tag;
        TickOffset<PropKind::Float> time, previous, rate;
        TickOffset<PropKind::Name> synch_group;
        TickOffset<PropKind::Object> pawn;
        bool td_sequence;
        TickBool playing, looping, snap, scale_speed, full_playback;
        TickBool no_notifies, issuing, synchronize, force_master, force_slave;
        TickOffset<PropKind::Float> notify_threshold, synch_offset, unsnapped;
        TickBool custom_playing;
        TickOffset<PropKind::Int> custom_child, target_child;
        TickOffset<PropKind::Float> pending_out, blend_left, share, share_target;
        Property* children;
        Property* targets;
        Property* child_weight = nullptr;
        Property* scale_type;
        TickBool locked, inverse, force_refpose, actor_end, loop_notify;
        TickOffset<PropKind::Float> rate_min, rate_max, base_speed, scale_value;
        Property* mapping;
        TickBool old_state, custom_blend;
        TickOffset<PropKind::Float> interp_time;
        Property* blend_in;
        Property* blend_out;
        Property* constraints;
        TickOffset<PropKind::Float> down_share, up_time, down_time;
        TickBool average_speed, by_acceleration;
        TickOffset<PropKind::Int> active_child, prev_enum, current_enum;
        TickOffset<PropKind::Float> lean_target, lean, balance;
        TickOffset<PropKind::Float> duration, out_time;
        TickOffset<PropKind::Int> turned;
        TickBool speed_blend, move_mode;

        explicit TickProps(Object* n) {
            weight = prop(n, "NodeTotalWeight");
            relevant = prop(n, "bRelevant");
            just_relevant = prop(n, "bJustBecameRelevant");
            skip_zero = prop(n, "bSkipTickWhenZeroWeight");
            tick_paused = prop(n, "bTickDuringPausedAnims");
            tag = prop(n, "NodeTickTag");
            custom_playing = prop(n, "bIsPlayingCustomAnim");
            custom_child = prop(n, "CustomChildIndex");
            pending_out = prop(n, "PendingBlendOutTime");
            blend_left = prop(n, "BlendTimeToGo");
            share = prop(n, "Child2Weight");
            share_target = prop(n, "Child2WeightTarget");
            children = prop(n, "Children");
            targets = prop(n, "TargetWeight");
            target_child = prop(n, "TargetChildIndex");
            synch_group = prop(n, "SynchGroupName");
            playing = prop(n, "bPlaying");
            looping = prop(n, "bLooping");
            rate = prop(n, "Rate");
            time = prop(n, "CurrentTime");
            previous = prop(n, "PreviousTime");
            no_notifies = prop(n, "bNoNotifies");
            notify_threshold = prop(n, "NotifyWeightThreshold");
            issuing = prop(n, "bIsIssuingNotifies");
            synchronize = prop(n, "bSynchronize");
            force_master = prop(n, "bForceAlwaysMaster");
            force_slave = prop(n, "bForceAlwaysSlave");
            synch_offset = prop(n, "SynchPosOffset");
            pawn = prop(n, "TdPawnOwner");
            snap = prop(n, "bSnapToKeyFrames");
            unsnapped = prop(n, "AccualCurrentTime");
            scale_speed = prop(n, "ScalePlayRateBySpeed");
            scale_type = prop(n, "ScalePlayRateType");
            full_playback = prop(n, "bForceFullPlayback");
            locked = prop(n, "bHasLockedAnimation");
            inverse = prop(n, "InversePlayRate");
            rate_min = prop(n, "RateMin");
            rate_max = prop(n, "RateMax");
            base_speed = prop(n, "BaseSpeed");
            scale_value = prop(n, "ScaleByValue");
            force_refpose = prop(n, "bForceRefposeWhenNotPlaying");
            actor_end = prop(n, "bCauseActorAnimEnd");
            loop_notify = prop(n, "bLoopingWithNotify");
            mapping = prop(n, "StateMapping");
            old_state = prop(n, "bUseOldState");
            interp_time = prop(n, "ForwardInterpTime");
            custom_blend = prop(n, "bUseCustomBlend");
            blend_in = prop(n, "BlendWeight");
            blend_out = prop(n, "BlendOutWeight");
            constraints = prop(n, "Constraints");
            down_share = prop(n, "BlendDownPerc");
            up_time = prop(n, "BlendUpTime");
            down_time = prop(n, "BlendDownTime");
            average_speed = prop(n, "bUseAverageSpeed");
            by_acceleration = prop(n, "bUseAcceleration");
            active_child = prop(n, "ActiveChildIndex");
            prev_enum = prop(n, "PreviousUsedEnum");
            current_enum = prop(n, "CurrentUsedEnum");
            lean_target = prop(n, "RandomLeanTarget");
            lean = prop(n, "RandomLean");
            balance = prop(n, "BalanceFactor");
            duration = prop(n, "Duration");
            out_time = prop(n, "BlendOutTime");
            turned = prop(n, "CurrentDeltaYaw");
            speed_blend = prop(n, "bScaleBlendTimeBySpeed");
            move_mode = prop(n, "bOnlyMoveMode");
            td_sequence = class_is(n, "TdAnimNodeSequence");
            if (children && children->pk == PropKind::Array) {
                if (Struct* type = prop_struct_type(prop_inner(children)))
                    child_weight = type->find_prop(names().make("Weight"));
            }
        }
    };
    // Shared by the trees of one linker, and kept by each tree that uses it.
    std::unordered_map<Class*, std::shared_ptr<const TickProps>> tick_classes;
    struct ClipProps {
        Property* length;
        Property* rate;
        Property* notifies;
        Property* time = nullptr;
        Property* notify = nullptr;
        int stride = 0;
        explicit ClipProps(Object* clip)
            : length(prop(clip, "SequenceLength")), rate(prop(clip, "RateScale")),
              notifies(prop(clip, "Notifies")) {
            Property* inner = notifies && notifies->pk == PropKind::Array ? prop_inner(notifies) : nullptr;
            if (Struct* ev = inner ? prop_struct_type(inner) : nullptr) {
                time = ev->find_prop(names().make("Time"));
                notify = ev->find_prop(names().make("Notify"));
                stride = prop_element_stride(inner);
            }
        }
    };
    std::unordered_map<Class*, ClipProps> clip_classes;
    SequenceLookup sequence_lookup;
    struct NodeProps {
        int synch_index = -1;
        const TickProps* tick = nullptr;
        const ClipProps* clip = nullptr;
        Property* blend_times = nullptr;
        Property* blend_time = nullptr;
        TickOffset<PropKind::Float> child2_weight;
        TickOffset<PropKind::Name> anim_seq_name;
        Property* root_bone_option = nullptr;
        Property* root_rotation_option = nullptr;
        RootProps root;
        Property* leg_space = nullptr;
        Property* no_weapon_pose = nullptr;
        Property* ignore_root_offset = nullptr;
        Property* camera_delta = nullptr;
    };
    std::vector<NodeProps> node_props;
    struct ObjectPropCacheEntry {
        Object* object = nullptr;
        const char* literal = nullptr;
        Property* prop = nullptr;
    };
    std::array<ObjectPropCacheEntry, 128> object_prop_cache{};
    std::vector<std::vector<float>> base_weights;
    std::vector<std::unique_ptr<BoneMask>> masks;
    // One UAnimNodeAimOffset of a policeman or of Faith. `x` and `y` are its aim, -1 to 1;
    // the bones are those of its profile with their ancestors. A waiting pose
    // shares the list, so another profile brings another list.
    struct AimNode {
        enum class Source : uint8_t { Legs, Run, Script, Angles, Follow, Land };
        int node;
        Source source;
        bool pitch, invert;
        int profile = -1;
        float x = 0.f, y = 0.f, steepness = 0.f;
        bool from_legs = false;             // Follow: the angle starts at the legs, not at the body
        float speed = 0.f, wanted = 0.f, value = 0.f;  // Follow. Land counts its seconds in value
        bool landing = false;
        float across[2] = {}, up[2] = {};  // the range of angles its poses cover, 0 for all
        float stretch = 0.f;  // how much further its poses can put a bone
        std::shared_ptr<const std::vector<AimBone>> bones;
    };
    std::vector<AimNode> aims;
    // A UTdAnimNodeTurn of Faith: she steps when her legs are left too far behind.
    struct TurnNode {
        int node;
        float extended;  // degrees
        TickBool playing;  // kept in the node: its script ends the step when the node loses its weight
        float legs_per_second = 0.f;
    };
    std::vector<TurnNode> turns;
    std::vector<int> random_nodes;  // UTdAnimNodeRandom: each end of its clip draws the next one
    // The UTdAnimNodeWeaponPoseOffset of the tree and what each of its profiles changes.
    struct WeaponPose {
        Object* node = nullptr;
        Property *disabled = nullptr, *index = nullptr;
        std::vector<std::shared_ptr<const PoseOffset>> profiles;
        std::vector<uint8_t> built;
    };
    WeaponPose weapon_pose;
    int eye_joint = -1, camera_joint = -1;
    AimLayout aim_layout;
    std::vector<BoneXform> aim_bones;
    // Typically one root on AT_Cop. Keep the saved contribution sparse,
    // including on the player trees which have no such node.
    struct IgnoredTransform {
        int node;
        size_t bone;
        Vec3 pos{};
        Quat rot{};
        float weight = 0.f;
    };
    std::vector<IgnoredTransform> ignored;
    PoseScratch pose_scratch;
    std::vector<AnimBlendState> blends;
    std::vector<uint8_t> has_blend;
    std::vector<AnimSequenceState> seq_states;
    std::vector<uint8_t> has_sequence;
    // Keep sequence iteration in the same graph traversal order as nodes.
    std::vector<int> sequence_order;
    std::vector<Object*> node_sequences;
    std::vector<SeqBinding*> sequence_entries;
    std::vector<Name> node_sequence_name;
    std::vector<float> tick_weights;
    // Mirror's Edge PC v536 TickAnimNodes (0x00d1dbe0) state: topological tick
    // order, additive weight accumulators, relevance latches, notify guard,
    // and per-component/per-node tick tags.
    int root_index = -1;
    Property* tick_tag = nullptr;
    Property* pause_anims = nullptr;
    Property* global_scale = nullptr;
    Property* use_raw = nullptr;
    Property* component_owner = nullptr;
    bool on_weapon = false;  // the tree of a weapon: its nodes follow the pawn that holds it
    Property* force_refpose = nullptr;
    Property* owner_mesh = nullptr;
    Property* owner_moves = nullptr;
    Property* owner_weapon = nullptr;
    Property* owner_controller = nullptr;
    TickBool cinematic_mode;  // of a PlayerController
    Class* player_controller = nullptr;
    Property* pawn_controller = nullptr;
    TickOffset<PropKind::Struct> actor_rotation;
    Property* remote_view_yaw = nullptr;
    Property* ladder_type = nullptr;
    Property* climb_down_fast = nullptr;
    Property* climb_left_hand = nullptr;
    ClassField climb_turn_angle;
    ClassField strafe, transfer_hint, swing_angle;
    ClassField grab_turn, grab_type, grab_before, grab_turn_angle, grab_sloped, wall_normal, ledge_normal;
    Property* owner_anim_controller = nullptr;
    Property* owner_forward = nullptr;
    Property* owner_attached = nullptr;
    Property* old_movement = nullptr;
    Property* walking_state = nullptr;
    Property* weapon_state = nullptr;
    Property* against_wall = nullptr;
    Property* dying_from_cover = nullptr;
    ClassField weapon_type, in_cover, animation_state, aim_state, aim_blend;
    ClassField cover_direction, controller_in_cover, cover_state, current_cover, cover_type;
    ClassField danger_mode, move_balance, pawn_mesh, pawn_forward, pawn_speed, pawn_velocity, pawn_acceleration, pawn_locks;
    std::vector<ClassField> move_blend_times;
    Property* anim_groups = nullptr;
    Property* group_name = nullptr;
    Property* group_rate = nullptr;
    Property* group_synch = nullptr;
    Property* group_notify = nullptr;
    int group_stride = 0;
    // Stream the node and class binding in the original topological order.
    struct TickEntry {
        Object* node;
        const TickProps* fields;
        int index;
    };
    std::vector<TickEntry> tick_order;
    std::vector<TickEntry> sequence_ticks;  // the entries of tick_order that play a sequence
    // A node without weight that skips its tick keeps the same values in its
    // object. A byte per place lets the walk skip a run of idle nodes
    // and lets a parent wake a later child with a single store.
    std::vector<uint8_t> tick_due;
    std::vector<int> tick_place;  // node index -> place in tick_order
    uint32_t skip_zero_seen = 0;  // World::skip_zero_stores
    void visit_all() { tick_due.assign(tick_order.size(), 1); }
    void give_weight(int node, float weight) {
        weight_acc[size_t(node)] += weight;
        if (weight != 0.f) tick_due[size_t(tick_place[size_t(node)])] = 1;
    }
    size_t next_due(size_t place) const {
        while (place < tick_due.size() && !tick_due[place]) ++place;
        return place;
    }
    std::vector<int> group_members;
    struct SynchGroup {
        int master = -1;
        std::vector<int> members;
    };
    struct SynchNode {
        Property* groups = nullptr;
        Property* seq_nodes = nullptr;
        Property* master = nullptr;
        Property* rate = nullptr;
        Property* fire_slaves = nullptr;
        Property* use_shared = nullptr;
        Property* shared_rel = nullptr;
        Property* shared_delta = nullptr;
        int stride = 0;
        std::vector<SynchGroup> indices;
    };
    std::vector<SynchNode> synch_nodes;
    std::vector<float> weight_acc;
    std::vector<uint8_t> node_relevant;
    std::vector<uint8_t> node_just_became_relevant;
    std::vector<uint8_t> node_issuing_notifies;
    std::vector<uint32_t> node_tick_tag;
    uint32_t pc_tick_tag = 0;
    uint32_t blend_tick = 0;  // independent of the resettable trace clock
    std::vector<uint32_t> last_blend_frame;
    std::vector<Object*> slot_sequence;
    bool is_me() const { return world && world->linker().profile() == GameProfile::MirrorsEdge; }
    // Root motion extracted by the last pose, in mesh space.
    Vec3 root_motion{0, 0, 0};
    bool has_root_motion = false;
    Property* root_motion_delta = nullptr;
    Property* root_motion_translation = nullptr;
    struct ConfiguredSequence {
        Object* slot = nullptr;
        int32_t anim_type = 0;
        uint64_t playback = 0;
    };
    std::vector<ConfiguredSequence> configured_sequences;
    std::vector<uint8_t> has_configured_sequence;
    std::vector<uint8_t> configured_slots;
    std::vector<uint8_t> control_active;
    std::vector<float> control_strength;
    // Both PC AT_C1P trees put SwingControl first on root, followed by
    // RootControl (translation only). Bind once per first-person instance.
    Object* swing = nullptr;
    Object* swing_root = nullptr;
    TickOffset<PropKind::Float> swing_strength, swing_target, swing_left;
    TickOffset<PropKind::Struct> swing_rotation, swing_translation, component_rotation;
    TickOffset<PropKind::Byte> root_translation_space;
    // Springs and noises that turn a bone in its own space. The fields hold for every control of a class.
    struct {
        TickOffset<PropKind::Float> strength, target, left;
        TickOffset<PropKind::Struct> rotation;
    } control_fields;
    struct NoiseFields {
        TickOffset<PropKind::Float> frequency, interpolation, max_velocity, min_velocity, timer;
        TickOffset<PropKind::Int> min_angle, max_angle, angle, angle_target, last_sign;
        TickOffset<PropKind::Byte> axis;
        TickBool alternate, by_velocity;
    } noise_fields;
    struct SpringFields {
        TickOffset<PropKind::Float> time, multiplier, max_velocity, min_velocity, heavy;
        TickOffset<PropKind::Int> min_angle, max_angle, lazy;
        TickOffset<PropKind::Byte> axis, source;
        TickBool real_time, positive, by_velocity;
    } spring_fields;
    TickOffset<PropKind::Float> real_delta;
    ClassField move_aim, lazy_spring;
    // The classes of move with an answer of their own to GetAimMode.
    enum class MoveAim : uint8_t { Field, Jump, Ledge, Ladder };
    struct { const Class* cls = nullptr; MoveAim aim = MoveAim::Field; } move_rule;
    TickBool spring_disabled;
    struct TurnControl {
        Object* object;
        size_t bone;
        bool spring;
        bool ticks;  // two bones can share a control: the first one ticks it (ControlTickTag on the PC)
        std::vector<int> strength_nodes;  // its strength is the weight of these nodes
    };
    struct PlacedTurn {
        std::string bone;
        Object* control;
        TickOffset<PropKind::Struct> rotation;
        TickOffset<PropKind::Float> strength;
    };
    std::vector<PlacedTurn> placed_turns;
    std::vector<TurnControl> turn_controls;  // in the order of the tree
    // A control that moves one bone by what the script writes in it: the hips when she looks down, the right shoulder with
    // a weapon for one hand.
    struct ShiftControl {
        Object* object;
        size_t bone;
        bool own_space, turns;
        TickOffset<PropKind::Struct> translation, rotation;
    };
    std::vector<ShiftControl> shift_controls;
    struct ArmControl { Object* object; size_t bone; bool right; };
    std::vector<ArmControl> arm_controls;
    // The head and the eyes of a policeman follow what he looks at.
    struct EyeControl {
        Object* object;
        size_t bone;
        bool ticks;  // two eyes can share a control
        EyeTurn turn;
    };
    size_t head_bone = 0;
    int head_chest = -1;
    Object* head_pitch = nullptr;
    Object* head_yaw = nullptr;
    std::vector<EyeControl> eye_controls;
    struct LidControl { Object* object; size_t bone; bool lower; float side; };
    std::vector<LidControl> lid_controls;
    HeadAim head_aim;
    TickOffset<PropKind::Struct> component_turn;
    // A control that pulls a hand. The recoil comes home by itself, a hand on a wall follows it, the script moves the others.
    struct LimbControl {
        enum class Kind : uint8_t { Script, Grip, Recoil, Wall };
        Object* object;
        Kind kind;
        LimbPull pull;       // what stays the same
        bool left, eased;
        TickOffset<PropKind::Struct> effector;
        TickOffset<PropKind::Byte> space;
        Vec3 elbow;
        std::vector<int> strength_nodes;
        float blend_in, blend_out;
        TickOffset<PropKind::Float> delay{};    // of a recoil
        TickOffset<PropKind::Struct> target{};  // of a wall, held in the box from `low` to `high`
        Vec3 low{}, high{}, offset{};
    };
    std::vector<LimbControl> limb_controls;  // right hand first: the left one holds what the right one carries
    struct FootOfTree {
        Object* object;
        LimbPull pull;
        std::vector<int> strength_nodes;
        bool eased;
        BoneSet chain;
    };
    std::vector<FootOfTree> foot_controls;
    int grip_node = -1;                      // the UTdAnimNodeIKEffectorController
    TickBool grip_off;
    std::vector<float> scale_rate_base;    // sequence -> BaseSpeed
    std::vector<float> scale_rate_value;   // sequence -> ScaleByValue
    std::vector<uint8_t> has_scale_rate;
    std::vector<uint8_t> locomotion_nodes; // sequence under BlendByMovement
    std::vector<AnimLeaf> leaves;
    std::vector<SkelVertex> skinned;
    std::vector<BoneXform> local_pose;
    std::vector<BoneXform> particle_bones;
    bool particle_bones_current = false;
    bool skinned_valid = false;
    bool init_done = false;
    bool init_ok = false;
    bool post_init = false;
    bool notes_done = false;
    int frame = 0;
    int movement = 0;
    float speed = 0.0f;
    float ground_speed = 0.0f;
    float global_rate = 1.0f;
    float trace_time = 0.0f;
    float tick_dt = 0.0f;
};

int node_index(const AnimTreeRuntime::Impl* im, Object* node) {
    const auto it = im->node_indices.find(node);
    return it == im->node_indices.end() ? -1 : it->second;
}

Object* node_object(const AnimTreeRuntime::Impl* im, int index) {
    return index >= 0 && size_t(index) < im->nodes.size() ? im->nodes[size_t(index)] : nullptr;
}

void resize_node_tables(AnimTreeRuntime::Impl* im) {
    PlanReader::settle_all();
    const size_t count = im->nodes.size();
    im->slots_listed = false;
    im->node_indices.clear();
    im->node_indices.reserve(count * 2 + 1);
    for (size_t i = 0; i < count; ++i) im->node_indices.emplace(im->nodes[i], int(i));
    im->kinds.assign(count, Kind::Other);
    im->children.assign(count, {});
    im->child_indices.assign(count, {});
    im->selector_kinds.assign(count, SelectorKind::Script);
    im->node_props.assign(count, {});
    im->object_prop_cache = {};
    im->base_weights.assign(count, {});
    im->masks.clear();
    im->masks.resize(count);
    im->blends.assign(count, {});
    im->has_blend.assign(count, 0);
    im->seq_states.assign(count, {});
    im->has_sequence.assign(count, 0);
    im->sequence_order.clear();
    im->node_sequences.assign(count, nullptr);
    im->sequence_entries.assign(count, nullptr);
    im->planned = false;
    im->node_sequence_name.assign(count, {});
    im->tick_weights.assign(count, -1.0f);
    im->tick_order.clear();
    im->sequence_ticks.clear();
    im->weight_acc.assign(count, 0.0f);
    im->node_relevant.assign(count, 0);
    im->node_just_became_relevant.assign(count, 0);
    im->node_issuing_notifies.assign(count, 0);
    im->node_tick_tag.assign(count, 0);
    im->last_blend_frame.assign(count, ~uint32_t(0));
    im->slot_sequence.assign(count, nullptr);
    im->configured_sequences.assign(count, {});
    im->has_configured_sequence.assign(count, 0);
    im->configured_slots.assign(count, 0);
    im->control_active.assign(count, 0);
    im->control_strength.assign(count, 0.0f);
    im->scale_rate_base.assign(count, 0.0f);
    im->scale_rate_value.assign(count, 0.0f);
    im->has_scale_rate.assign(count, 0);
    im->locomotion_nodes.assign(count, 0);
}

Property* cached_object_prop(AnimTreeRuntime::Impl* im, Object* object, const char* literal) {
    if (!object || !object->cls) return nullptr;
    const uintptr_t object_key = reinterpret_cast<uintptr_t>(object) >> 4;
    const uintptr_t literal_key = reinterpret_cast<uintptr_t>(literal) >> 3;
    const size_t slot = (object_key * 0x9e3779b1u + literal_key * 0x85ebca77u) &
                        (im->object_prop_cache.size() - 1);
    auto& entry = im->object_prop_cache[slot];
    if (entry.object == object && entry.literal == literal) return entry.prop;
    Property* value = prop(object, literal);
    entry = {object, literal, value};
    return value;
}

bool cached_bool(AnimTreeRuntime::Impl* im, Object* object, const char* literal, bool fallback = false) {
    return read_bool(object, cached_object_prop(im, object, literal), fallback);
}

float cached_float(AnimTreeRuntime::Impl* im, Object* object, const char* literal, float fallback = 0.0f) {
    return read_float(object, cached_object_prop(im, object, literal), fallback);
}

uint8_t cached_byte(AnimTreeRuntime::Impl* im, Object* object, const char* literal, uint8_t fallback = 0) {
    const Property* p = cached_object_prop(im, object, literal);
    if (!p || p->pk != PropKind::Byte || !object || !object->props) return fallback;
    return *(object->props + p->offset);
}

Vec3 read_vec(Object* object, const Property* p) {
    Vec3 v{0, 0, 0};
    if (p && p->pk == PropKind::Struct && object && object->props) {
        Struct* type = prop_struct_type(p);
        if (!type || type->props_size >= int32_t(sizeof v)) std::memcpy(&v, object->props + p->offset, sizeof v);
    }
    return v;
}

Vec3 cached_vec(AnimTreeRuntime::Impl* im, Object* object, const char* literal) {
    return read_vec(object, cached_object_prop(im, object, literal));
}

bool requests_walk(AnimTreeRuntime::Impl* im, Object* owner) {
    const float walking = cached_float(im, owner, "MaxWalkingSpeed");
    const float requested = cached_float(im, owner, "GroundSpeed");
    return cached_bool(im, owner, "bIsWalking") ||
           (walking > 0.f && requested > 0.f && requested <= walking);
}

AnimTreeRuntime::AnimTreeRuntime(World& world, Object* component) : impl_(new Impl) {
    impl_->world = &world;
    impl_->anim_cache = &cache(world.linker());
    impl_->component = component;
}

AnimTreeRuntime::~AnimTreeRuntime() {
    PlanReader::settle_all();
    // Cooked nodes outlive this runtime and can be reused by another world.
    // Instance nodes are owned by the VM with the rest of the component tree.
    for (auto* node : impl_->cooked_bound_nodes)
        if (get_object(node, "SkelComponent") == impl_->component)
            set_object(node, "SkelComponent", nullptr);
    if (impl_->cooked_component_owner && get_object(impl_->component, "Owner") == impl_->owner)
        set_object(impl_->component, "Owner", nullptr);
    delete impl_;
}

Object* AnimTreeRuntime::component() const { return impl_->component; }
Object* AnimTreeRuntime::owner() const { return impl_->owner; }
const std::vector<Object*>& AnimTreeRuntime::nodes() const { return impl_->nodes; }
const std::vector<Object*>& AnimTreeRuntime::slot_nodes() const {
    auto& slots = impl_->slot_nodes;
    const auto list = [&](std::vector<Object*>& out) {
        out.clear();
        for (Object* node : impl_->nodes)
            if (apt::is_a(node, "AnimNodeSlot")) out.push_back(node);
    };
    if (!impl_->slots_listed) list(slots), impl_->slots_listed = true;
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_CHECK_FIELD_ROWS") != nullptr;
    std::vector<Object*> again;
    if (check && (list(again), again != slots)) throw std::logic_error("other slots of an animation tree");
#endif
    return slots;
}

namespace {

int choose_child(AnimTreeRuntime::Impl* im, int node);
void bind_weapon_tree(AnimTreeRuntime::Impl* im);
void update_owner_state(AnimTreeRuntime::Impl* im);

// Marks every sequence node below `node` as ground locomotion or as a child of
// an AnimNodeScaleRateBySpeed, with that node's BaseSpeed/ScaleByValue.
void mark_subtree(AnimTreeRuntime::Impl* im, Object* node, bool locomotion, bool scale,
                  float base_speed, float scale_value, int depth) {
    const int ni = node_index(im, node);
    if (ni < 0 || depth > 64) return;
    const Kind k = im->kinds[size_t(ni)];
    // Script-driven custom anims (AnimNodeSlot children) are not locomotion:
    // they play their own clip and rate.
    if (k == Kind::Slot) return;
    if (k == Kind::Sequence || k == Kind::Directional) {
        if (locomotion) im->locomotion_nodes[size_t(ni)] = 1;
        if (scale) {
            im->scale_rate_base[size_t(ni)] = base_speed;
            im->scale_rate_value[size_t(ni)] = scale_value;
            im->has_scale_rate[size_t(ni)] = 1;
        }
    }
    for (Object* child : im->children[size_t(ni)])
        mark_subtree(im, child, locomotion, scale, base_speed, scale_value, depth + 1);
}

// Two halves, each made when the build of a tree asked for it before, so that an absent name
// still enters the name table at the same moment.
const NodeClass& node_kinds(AnimCache& c, Object* node, const Class* control) {
    NodeClass& row = node_class(c, node);
    if (row.kinds) return row;
    row.kinds = true;
    row.kind = control && node->is_a(control) ? Kind::SkelControl : kind_of(node);
    row.selector = selector_kind_of(node);
    return row;
}
RootProps root_props(Object* node) {
    return {prop(node, "bIgnoreRootOffset"), prop(node, "bZeroRootRotation"), prop(node, "bZeroRootTranslation")};
}
const NodeClass& node_fields(AnimCache& c, Object* node) {
    NodeClass& row = node_class(c, node);
    if (row.bound) return row;
    row.bound = true;
    row.blend_times = prop(node, "BlendTimes");
    row.blend_time = prop(node, "BlendTime");
    row.child2_weight = prop(node, "Child2Weight");
    row.anim_seq_name = prop(node, "AnimSeqName");
    row.root_bone_option = prop(node, "RootBoneOption");
    row.root_rotation_option = prop(node, "RootRotationOption");
    row.root = root_props(node);
    return row;
}

template<class Visit>
void each_control_list(AnimTreeRuntime::Impl* im, Visit visit) {
    const auto* lists = get_array(im->tree_root, "SkelControlLists");
    auto* inner = lists ? prop_inner(prop(im->tree_root, "SkelControlLists")) : nullptr;
    auto* list = inner ? prop_struct_type(inner) : nullptr;
    auto* bone = list ? list->find_prop(names().make("BoneName")) : nullptr;
    auto* head = list ? list->find_prop(names().make("ControlHead")) : nullptr;
    if (!bone || !head || !lists->data) return;
    for (int32_t i = 0; i < lists->num; ++i) {
        const auto* entry = static_cast<const uint8_t*>(lists->data) + size_t(i) * size_t(prop_element_stride(inner));
        Name name;
        Object* control;
        std::memcpy(&name, entry + bone->offset, sizeof name);
        std::memcpy(&control, entry + head->offset, sizeof control);
        visit(name, control);
    }
}

bool init_graph(AnimTreeRuntime::Impl* im) {
    if (im->tree_root) return true;
    perf::SpawnPart cost(perf::SpawnTime::Build);
    im->tree_root = get_object(im->component, "AnimTreeTemplate");
    if (im->tree_root && im->tree_root->synthesized) {
        // As for the mesh: a startup default can name a tree that only the levels carry, and the PC reads it at the
        // import. Only this instance changes, the default stays ready for the next level.
        im->tree_root = im->world->linker().loaded_copy(im->tree_root, "AnimTree");
        im->world->set_object(im->component, "AnimTreeTemplate", im->tree_root);
    }
    if (!im->tree_root) {
        im->world->note_once("animtree: component has no AnimTreeTemplate");
        return false;
    }
    // The template is shared by every actor with this tree and stays when
    // their level leaves. As USkeletalMeshComponent::Attach (0x00d24ae0) and
    // SetAnimTreeTemplate (0x00d246d0), work on a copy, whether script made
    // the actor or a level placed it.
    Object* owner = im->component->outer;
    if (im->tree_root->cls && owner && owner->is_a(im->world->actor_class()) &&
        !(owner->flags & (RF_ClassDefaultObject | RF_ArchetypeObject))) {
        Object* instance = get_object(im->component, "Animations");
        if (!instance || instance->outer != im->component || instance->archetype != im->tree_root) {
            perf::SpawnPart copying(perf::SpawnTime::Copy);
            instance = im->world->new_subobject(im->tree_root->cls, im->component, im->tree_root);
            im->world->instance_template_children(instance, im->tree_root);
        }
        im->tree_root = instance;
        if (im->world->linker().profile() == GameProfile::MirrorsEdge)
            set_object(im->component, "Animations", instance);
    }
    collect_nodes(*im->anim_cache, im->tree_root, &im->nodes);
    resize_node_tables(im);
    auto* control = im->world->linker().profile() == GameProfile::MirrorsEdge ?
        im->world->linker().find_class("Engine.SkelControlBase") : nullptr;
    const Name plain_blend = names().make("AnimNodeBlend");
    for (size_t ni = 0; ni < im->nodes.size(); ++ni) {
        Object* n = im->nodes[ni];
        if (nodes_slow || !n->cls) {
            im->kinds[ni] = control && n->is_a(control) ? Kind::SkelControl : kind_of(n);
            im->selector_kinds[ni] = selector_kind_of(n);
        } else {
            const auto& row = node_kinds(*im->anim_cache, n, control);
            im->kinds[ni] = row.kind;
            im->selector_kinds[ni] = row.selector;
        }
        if (im->kinds[ni] == Kind::Other && im->is_me() && n->cls && n->cls->name == plain_blend) im->kinds[ni] = Kind::Blend;
        if (im->selector_kinds[ni] == SelectorKind::Speed && !im->is_me()) im->selector_kinds[ni] = SelectorKind::Script;
        if (control && !n->package) set_object(n, "SkelComponent", im->component);
    }
    if (control && owner && class_is(owner, "SkeletalMeshActor")) {
        // FindSkelControl initializes the graph even when the placed mesh
        // does not need a runtime skeleton. Keep only the instance nodes.
        im->component_turn = prop(im->component, "Rotation");
        each_control_list(im, [&](Name bone, Object* node) {
            for (size_t n = 0; node && n < im->nodes.size(); ++n, node = get_object(node, "NextControl")) {
                if (!node->cls || node->cls->name != names().make("SkelControlSingleBone") ||
                    !get_bool(node, "bApplyRotation") || !get_bool(node, "bAddRotation") ||
                    get_bool(node, "bApplyTranslation") || get_byte(node, "BoneRotationSpace") != 1) continue;
                im->placed_turns.push_back({names().str(bone), node, prop(node, "BoneRotation"), prop(node, "ControlStrength")});
            }
        });
    }
    return true;
}

std::vector<int> nodes_of_strength(AnimTreeRuntime::Impl* im, Object* control) {
    std::vector<int> out;
    if (!get_bool(control, "bSetStrengthFromAnimNode")) return out;
    const auto wanted = plain_array<Name>(control, "StrengthAnimNodeNameList");
    for (size_t ni = 0; ni < im->nodes.size(); ++ni)
        if (std::find(wanted.begin(), wanted.end(), get_name(im->nodes[ni], "NodeName")) != wanted.end()) out.push_back(int(ni));
    return out;
}

// A control of a hand. False for every other class.
bool bind_limb(AnimTreeRuntime::Impl* im, Object* control, size_t hand) {
    using Kind = AnimTreeRuntime::Impl::LimbControl::Kind;
    const bool recoil = class_is(control, "TdSkelControlRecoil"), wall = class_is(control, "TdSkelControlAgainstWall");
    if (!recoil && !wall && !class_is(control, "TdSkelControlLimb")) return false;
    const auto& bones = im->mesh_entry->mesh.bones;
    const int forearm = bones[hand].parent, arm = forearm > 0 ? bones[size_t(forearm)].parent : 0;
    const auto bone_named = [&](const char* field) {
        const auto found = im->mesh_entry->bone_by_name.find(names().str(get_name(control, field)));
        return found == im->mesh_entry->bone_by_name.end() ? -1 : int(found->second);
    };
    const auto elbow_space = get_byte(control, "JointTargetLocationSpace"), space = get_byte(control, "EffectorLocationSpace");
    const bool on_arm = elbow_space == 3 || (elbow_space == 5 && bone_named("JointTargetSpaceBoneName") == forearm);
    if (get_byte(control, "BoneAxis") != 1 || get_byte(control, "JointAxis") != 2 || arm <= 0 ||
        (!on_arm && elbow_space != 0) || (space == 5 && bone_named("EffectorSpaceBoneName") < 0) ||
        get_bool(control, "bMaintainEffectorRelRot") || get_bool(control, "bInterpolateLocation") ||
        get_bool(control, "bClampLocation")) {
        im->world->note_once("animtree: the bones of " + control->path() + " are left alone");
        return true;
    }
    LimbPull pull;
    pull.arm = size_t(arm);
    pull.forearm = size_t(forearm);
    pull.hand = hand;
    pull.elbow_on_arm = on_arm;
    pull.from_hand = get_bool(control, "bInvertBoneAxis");
    pull.joint_flipped = get_bool(control, "bInvertJointAxis");
    pull.keeps_roll = get_bool(control, "bDisableRotationAdjustment");
    pull.takes_turn = get_bool(control, "bTakeRotationFromEffectorSpace");
    pull.before_springs = recoil;
    if (space == 5) pull.from = bone_named("EffectorSpaceBoneName");
    const bool grips = get_name(control, "ControlName") == names().make("LeftHandLocalIKController");
    im->limb_controls.push_back({control, recoil ? Kind::Recoil : wall ? Kind::Wall : grips ? Kind::Grip : Kind::Script, pull,
                                 wall && get_bool(control, "bLeftHand"), get_bool(control, "bEnableEaseInOut"),
                                 prop(control, "EffectorLocation"), prop(control, "EffectorLocationSpace"),
                                 get_vec(control, "JointTargetLocation"), nodes_of_strength(im, control),
                                 std::max(get_float(control, "BlendInTime"), 0.f), std::max(get_float(control, "BlendOutTime"), 0.f)});
    auto& c = im->limb_controls.back();
    if (recoil) c.delay = prop(control, "RecoverDelay");
    if (wall) {
        c.target = prop(control, "TargetLocation");
        c.low = get_vec(control, "MinLocation"), c.high = get_vec(control, "MaxLocation");
        c.offset = get_vec(control, "HandOffset");
    }
    im->control_fields.strength = prop(control, "ControlStrength");
    im->control_fields.target = prop(control, "StrengthTarget");
    im->control_fields.left = prop(control, "BlendTimeToGo");
    return true;
}

// Adds a bone and its ancestors, with the parent cutoff of the full pose.
void add_chain(const SkelMesh& mesh, size_t index, BoneSet& out) {
    while (index < BoneSet::limit && !out.has(index)) {
        out.set(index);
        const int parent = mesh.bones[index].parent;
        if (parent < 0 || size_t(parent) >= index) break;
        index = size_t(parent);
    }
}

// A control that puts a foot on the ground.
bool bind_foot(AnimTreeRuntime::Impl* im, Object* control, size_t foot) {
    if (!class_is(control, "TdSkelControlFootPlacement")) return false;
    const auto& bones = im->mesh_entry->mesh.bones;
    const int leg = bones[foot].parent, thigh = leg > 0 ? bones[size_t(leg)].parent : 0;
    if (get_byte(control, "BoneAxis") != 2 || get_byte(control, "JointAxis") != 1 || thigh <= 0 ||
        get_byte(control, "JointTargetLocationSpace") != 3 || get_bool(control, "bMaintainEffectorRelRot") ||
        get_bool(control, "bTakeRotationFromEffectorSpace")) {
        im->world->note_once("animtree: the bones of " + control->path() + " are left alone");
        return true;
    }
    LimbPull pull;
    pull.arm = size_t(thigh), pull.forearm = size_t(leg), pull.hand = foot;
    pull.along_y = true;
    pull.from_hand = get_bool(control, "bInvertBoneAxis");
    pull.joint_flipped = get_bool(control, "bInvertJointAxis");
    pull.elbow = get_vec(control, "JointTargetLocation");
    // Only the indices are fixed. The next foot must still see the preceding pulls.
    BoneSet chain;
    if (bones.size() <= BoneSet::limit) add_chain(im->mesh_entry->mesh, foot, chain);
    im->foot_controls.push_back({control, pull, nodes_of_strength(im, control), get_bool(control, "bEnableEaseInOut"), chain});
    im->control_fields.strength = prop(control, "ControlStrength");
    im->control_fields.target = prop(control, "StrengthTarget");
    im->control_fields.left = prop(control, "BlendTimeToGo");
    return true;
}

// The hips and the right shoulder of Faith. SwingPose has the two controls of the root.
bool bind_shift(AnimTreeRuntime::Impl* im, Object* control, size_t bone) {
    if (!im->td_player || !bone || control->cls->name != names().make("SkelControlSingleBone") ||
        !get_bool(control, "bApplyTranslation") || !get_bool(control, "bAddTranslation")) return false;
    const auto space = get_byte(control, "BoneTranslationSpace");
    const bool turns = get_bool(control, "bApplyRotation");
    if ((space != 1 && space != 4) || (turns && get_byte(control, "BoneRotationSpace") != 4)) return false;
    im->shift_controls.push_back({control, bone, space == 4, turns, prop(control, "BoneTranslation"),
                                  prop(control, "BoneRotation")});
    im->component_turn = prop(im->component, "Rotation");
    return true;
}

// The arms of Faith and what they hold follow her view up and down (TdSkelControlAim1p).
bool bind_arm(AnimTreeRuntime::Impl* im, Object* control, size_t bone) {
    if (!im->td_player || !bone || !class_is(control, "TdSkelControlAim1p")) return false;
    const auto side = get_byte(control, "AimingType");
    if (side != 2 && side != 3) return false;
    im->arm_controls.push_back({control, bone, side == 2});
    im->component_turn = prop(im->component, "Rotation");
    im->control_fields.strength = prop(control, "ControlStrength");
    im->control_fields.target = prop(control, "StrengthTarget");
    im->control_fields.left = prop(control, "BlendTimeToGo");
    return true;
}

// The controls of the head of a policeman and of his eyes. TdHeadFocusHandler.Tick gives their strength and their aim.
bool bind_look(AnimTreeRuntime::Impl* im, Object* control, size_t bone) {
    if (im->td_player || !bone || bot_heads_off) return false;
    const auto of = [&](Name name) {
        const auto found = im->mesh_entry->bone_by_name.find(names().str(name));
        return found == im->mesh_entry->bone_by_name.end() ? -1 : int(found->second);
    };
    const auto called = get_name(control, "ControlName");
    const auto kind = control->cls->name;
    if (kind == names().make("TdSkelControlHeadAim") && get_bool(control, "bApplyRotation")) {
        const auto space = get_byte(control, "BoneRotationSpace");
        if (called == names().make("HeadOffsetPitch") && space == 4) {
            im->head_pitch = control;
        } else if (called == names().make("HeadOffsetYaw") && space == 5) {
            im->head_yaw = control;
            im->head_chest = of(get_name(control, "RotationSpaceBoneName"));
        } else {
            return false;
        }
        im->head_bone = bone;
    } else if (kind == names().make("TdSkelControlHeadAim") && get_bool(control, "bApplyTranslation") &&
               get_byte(control, "BoneTranslationSpace") == 4) {
        const std::string text = names().str(called);  // LeftUpEyelidControl to RightLowEyelidControl2
        if (text.find("Eyelid") == std::string::npos) return false;
        const bool mirrored = text == "RightUpEyelidControl" || text == "RightLowEyelidControl";
        im->lid_controls.push_back({control, bone, text.find("Low") != std::string::npos, mirrored ? -1.f : 1.f});
    } else if (kind == names().make("TdSkelControlLookAt") && get_byte(control, "LookAtAxis") == 4 &&
               get_byte(control, "UpAxis") == 2 && get_bool(control, "bEnableLimit") &&
               get_byte(control, "TargetLocationSpace") == 0) {
        EyeTurn eye{};
        eye.bone = bone;
        eye.rest_tweak = get_vec(control, "LimitCenterTweak");
        eye.reach = get_float(control, "MaxAngle") * 3.14159265f / 180.f;
        eye.level = get_bool(control, "bDefineUpAxis");
        eye.axis_flipped = get_bool(control, "bInvertLookAtAxis");
        eye.up_flipped = get_bool(control, "bInvertUpAxis");
        const bool ticks = std::none_of(im->eye_controls.begin(), im->eye_controls.end(),
                                        [&](const auto& other) { return other.object == control; });
        im->eye_controls.push_back({control, bone, ticks, eye});
    } else {
        return false;
    }
    im->control_fields.strength = prop(control, "ControlStrength");
    im->control_fields.target = prop(control, "StrengthTarget");
    im->control_fields.left = prop(control, "BlendTimeToGo");
    im->component_turn = prop(im->component, "Rotation");
    return true;
}

// The fields of a spring or of a noise, the same for every control of the class.
void bind_control_fields(AnimTreeRuntime::Impl* im, Object* n, bool springs) {
    im->control_fields = {prop(n, "ControlStrength"), prop(n, "StrengthTarget"), prop(n, "BlendTimeToGo"),
                          prop(n, "BoneRotation")};
    if (springs)
        im->spring_fields = {prop(n, "InterpolateTime"), prop(n, "SpringMultiplier"), prop(n, "MaxVelocity"),
                             prop(n, "MinVelocity"), prop(n, "HeavyWeaponModifier"), prop(n, "MinAngle"),
                             prop(n, "MaxAngle"), prop(n, "LazyRotation"), prop(n, "AffectedAxis"),
                             prop(n, "SourceAxis"), prop(n, "bIgnoreSlomo"), prop(n, "bOnlyPositiveInput"),
                             prop(n, "bScaleByVelocity")};
    else
        im->noise_fields = {prop(n, "Frequency"), prop(n, "TargetInterpolationTime"), prop(n, "MaxVelocity"),
                            prop(n, "MinVelocity"), prop(n, "TimeToUpdate"), prop(n, "MinAngle"),
                            prop(n, "MaxAngle"), prop(n, "CurrentAngle"), prop(n, "TargetAngle"),
                            prop(n, "LastSign"), prop(n, "AffectedAxis"), prop(n, "bAlwaysSwitchSign"),
                            prop(n, "bScaleByVelocity")};
}

// The controls of these two classes. Of Faith: the view leans in a turn and shakes, the arms and the right hand stay
// behind, the arms swing as she walks, and her head moves a little. Of a policeman: the chest runs ahead of his turn.
void bind_turn_controls(AnimTreeRuntime::Impl* im) {
    im->turn_controls.clear();
    im->limb_controls.clear();
    im->foot_controls.clear();
    im->shift_controls.clear();
    im->arm_controls.clear();
    im->eye_controls.clear();
    im->lid_controls.clear();
    im->head_bone = 0, im->head_chest = -1;
    im->head_pitch = im->head_yaw = nullptr;
    im->grip_node = -1;
    auto* noise = im->world->linker().find_class("TdGame.TdSkelControlRandom");
    auto* spring = im->world->linker().find_class("TdGame.TdSkelControlLazySpring");
    if ((!im->td_player && !im->td_bot) || !noise || !spring) return;
    each_control_list(im, [&](Name name, Object* control) {
        const auto found = im->mesh_entry->bone_by_name.find(names().str(name));
        if (found == im->mesh_entry->bone_by_name.end()) return;
        if (!im->new_poses && (!im->td_player || name != names().make("EyeJoint"))) return;
        for (int length = 0; control && length < 8; ++length, control = get_object(control, "NextControl")) {
            if (im->new_poses && (bind_limb(im, control, size_t(found->second)) ||
                                  bind_foot(im, control, size_t(found->second)) ||
                                  bind_shift(im, control, size_t(found->second)) ||
                                  bind_arm(im, control, size_t(found->second)) ||
                                  bind_look(im, control, size_t(found->second)))) continue;
            const bool springs = control->is_a(spring);
            if ((!springs && !control->is_a(noise)) || !get_bool(control, "bApplyRotation") ||
                get_byte(control, "BoneRotationSpace") != 4) continue;
            const auto same = [&](const auto& other) { return other.object == control; };
            const bool ticks = std::none_of(im->turn_controls.begin(), im->turn_controls.end(), same);
            im->turn_controls.push_back({control, size_t(found->second), springs, ticks, nodes_of_strength(im, control)});
            bind_control_fields(im, control, springs);
        }
    });
    // The branch of LeftHand_GameIK is composed first (PrioritizedSkelBranches), and it hangs from the right hand.
    if (!im->limb_controls.empty()) {
        const auto grip = im->mesh_entry->bone_by_name.find("LeftHand_GameIK");
        const auto carries = [&](const auto& control) {
            int b = grip == im->mesh_entry->bone_by_name.end() ? -1 : int(grip->second);
            while (b > 0 && size_t(b) != control.pull.hand) b = im->mesh_entry->mesh.bones[size_t(b)].parent;
            return b > 0;
        };
        std::stable_partition(im->limb_controls.begin(), im->limb_controls.end(), carries);
        for (size_t ni = 0; ni < im->nodes.size(); ++ni)
            if (class_is(im->nodes[ni], "TdAnimNodeIKEffectorController"))
                im->grip_node = int(ni), im->grip_off = prop(im->nodes[ni], "bDisable");
    }
    im->real_delta = prop(im->world->world_info(), "SavedDeltaSeconds");
}

// The share of the full speed that both classes can scale their angles by.
float speed_share(Object* pawn, float least, float most) {
    const auto v = get_vec(pawn, "Velocity");
    return std::max(0.f, std::min(1.f, std::max(least, std::sqrt(v.x * v.x + v.y * v.y)) / most));
}

bool heavy_weapon(AnimTreeRuntime::Impl* im) {
    auto* weapon = read_object(im->owner, im->owner_weapon);
    return read_byte(weapon, im->weapon_type.resolve(weapon, "WeaponType")) == 1;
}

// The three axes of the PC in these classes: 0 yaw, 1 pitch, 2 roll.
int32_t& axis_of(Rot3& r, uint8_t axis) { return axis == 1 ? r.pitch : axis == 2 ? r.roll : r.yaw; }

// A spring that does not scale by the speed rests in a move of aim mode 3: ATdPawn::GetAimMode (012BA920) gives 3 for no
// other. The controller of a policeman's animations switches all of his (0120CFB0).
bool spring_wanted(AnimTreeRuntime::Impl* im, Object* control) {
    if (!read_bool(control, im->spring_fields.by_velocity)) {
        auto* move = array_object(read_array(im->owner, im->owner_moves), int(cached_byte(im, im->owner, "MovementState")));
        if (read_byte(move, im->move_aim.resolve(move, "AimMode")) == 3) return false;
    }
    auto* animations = im->td_bot ? read_object(im->owner, im->owner_anim_controller) : nullptr;
    return !animations || (read_bool(animations, im->lazy_spring.resolve(animations, "bUseLazySpring")) &&
                           !read_bool(im->owner, im->spring_disabled));
}

// UTdSkelControlLazySpring::TickSkelControl (GOG 01223210), before the strength of its parent. A direction follows the
// controller late, and the bone turns by a part of what is left. False without a controller: the strength stands still too.
bool tick_spring(AnimTreeRuntime::Impl* im, Object* control, float dt) {
    const auto& f = im->spring_fields;
    auto* controller = read_object(im->owner, im->pawn_controller);
    if (!controller) return false;
    auto aim = im->actor_rotation.read(controller, Rot3{});
    const int want = int16_t(axis_of(aim, f.source.read(control, uint8_t{})));
    if (!spring_wanted(im, control)) {
        if (read_float(control, im->control_fields.strength) >= 1.f) me_set_control_strength(*im->world, control, 0.f, .1f);
    } else if (read_float(control, im->control_fields.strength) <= 0.f) {
        write_int(control, f.lazy, want);
        me_set_control_strength(*im->world, control, 1.f, .1f);
    }
    if (read_float(control, im->control_fields.strength) <= 1.e-5f) return true;
    if (read_bool(control, f.real_time)) dt = read_float(im->world->world_info(), im->real_delta);
    int lazy = read_int(control, f.lazy);
    const float behind = float(int16_t(want - lazy)), far = std::fabs(behind);
    // At least one unit, at most what is left.
    const float step = std::min(std::max(dt / std::max(read_float(control, f.time), .03f) * far, 1.f), far);
    lazy += int(behind < 0.f ? -step : step);
    write_int(control, f.lazy, lazy);
    int rest = int16_t(want - lazy);
    if (read_bool(control, f.positive)) rest = std::abs(rest);
    if (read_bool(control, f.by_velocity))
        rest = int(float(rest) * speed_share(im->owner, read_float(control, f.min_velocity),
                                             read_float(control, f.max_velocity)));
    float part = read_float(control, f.multiplier);
    if (heavy_weapon(im)) part *= read_float(control, f.heavy);
    auto rotation = im->control_fields.rotation.read(control, Rot3{});
    axis_of(rotation, f.axis.read(control, uint8_t{})) =
        std::min(std::max(int(float(rest) * part), read_int(control, f.min_angle)), read_int(control, f.max_angle));
    im->control_fields.rotation.write(control, rotation);
    return true;
}

// UTdSkelControlRandom::TickSkelControl (GOG 01223560), before the strength of its parent.
void tick_noise(AnimTreeRuntime::Impl* im, Object* control, float dt) {
    const auto& f = im->noise_fields;
    float timer = read_float(control, f.timer);
    int target = read_int(control, f.angle_target);
    if (timer <= 0.f) {
        const int low = read_int(control, f.min_angle), span = read_int(control, f.max_angle) - low + 1;
        target = low + (span ? int(core_natives_noise_rand()) % span : 0);
        if (read_bool(control, f.alternate)) {
            const int last = read_int(control, f.last_sign);
            if ((target > 0) - (target < 0) == last) target = -target;
            write_int(control, f.last_sign, -last);
        }
        if (im->owner) {
            if (read_bool(control, f.by_velocity))
                target = int(float(target) * speed_share(im->owner, read_float(control, f.min_velocity),
                                                       read_float(control, f.max_velocity)));
            // A heavy weapon and WeaponAnimState 2 keep the view still.
            if (heavy_weapon(im) || read_byte(im->owner, im->weapon_state) == 2) target = 0;
        }
        write_int(control, f.angle_target, target);
        timer = read_float(control, f.frequency);
        im->control_fields.rotation.write(control, Rot3{});
    } else {
        timer -= dt;
    }
    write_float(control, f.timer, timer);
    const int angle = read_int(control, f.angle);
    const float step = std::min(1.f, read_float(control, f.interpolation) * dt * 30.f);
    const int next = int16_t(angle + int(float(int16_t(target - angle)) * step));
    write_int(control, f.angle, next);
    auto rotation = im->control_fields.rotation.read(control, Rot3{});
    axis_of(rotation, f.axis.read(control, uint8_t{})) = next;
    im->control_fields.rotation.write(control, rotation);
}

// UTdSkelControlRecoil::TickSkelControl (GOG 01222B60), after the strength of its parent. AddImpulse, a script, puts the
// hand back at a shot. It waits, then comes home.
void tick_recoil(AnimTreeRuntime::Impl::LimbControl& c, float dt) {
    const float delay = read_float(c.object, c.delay);
    if (delay > 0.f) return write_float(c.object, c.delay, delay - dt);
    auto effector = c.effector.read(c.object, Vec3{});
    if (effector.x <= 0.f) return;
    effector.x -= std::max(get_float(c.object, "InterpFactor") * effector.x * dt, get_float(c.object, "MinInterpValue"));
    c.effector.write(c.object, effector);
}

// From the world to the space of the bones.
Vec3 to_component(AnimTreeRuntime::Impl* im, Vec3 p) {
    const auto& mesh = im->mesh_entry->mesh;
    const Quat basis = quat_from_rot({mesh.rot_origin[0], mesh.rot_origin[1], mesh.rot_origin[2]});
    const auto world_of = [&](Vec3 v, bool direction) {
        v = quat_rotate(basis, v);
        return animtree_component_to_world(*im->world, im->component, im->owner, &v, direction) ? v : Vec3{};
    };
    // The axes as directions: between two points of the world, far from its middle, they would lose 0.07 units.
    const Vec3 from = world_of(mesh.mesh_origin, false);
    const auto axis = [&](const Vec3& tip) {
        const Vec3 d = world_of(tip, true);
        return ((p.x - from.x) * d.x + (p.y - from.y) * d.y + (p.z - from.z) * d.z) / (d.x * d.x + d.y * d.y + d.z * d.z);
    };
    return {axis({1, 0, 0}), axis({0, 1, 0}), axis({0, 0, 1})};
}

// UTdSkelControlAgainstWall::TickSkelControl (GOG 012246B0), after the strength of its parent.
void tick_wall_hand(AnimTreeRuntime::Impl* im, AnimTreeRuntime::Impl::LimbControl& c, float dt) {
    const auto inside = [&](Vec3 v) {
        const auto axis = [](float x, float a, float b) { return std::min(std::max(x, a), b); };
        return Vec3{axis(v.x, c.low.x, c.high.x), axis(v.y, c.low.y, c.high.y), axis(v.z, c.low.z, c.high.z)};
    };
    const int state = cached_byte(im, im->owner, "AgainstWallState");
    if (state == 1 || state == (c.left ? 2 : 3)) {
        auto touched = get_vec(im->owner, c.left ? "AgainstWallLeftHand" : "AgainstWallRightHand");
        touched = {touched.x + c.offset.x, touched.y + c.offset.y, touched.z + c.offset.z};
        c.target.write(c.object, inside(to_component(im, touched)));
    }
    const auto target = c.target.read(c.object, Vec3{});
    auto now = c.effector.read(c.object, Vec3{});
    const Vec3 d{target.x - now.x, target.y - now.y, target.z - now.z};
    if (d.x * d.x + d.y * d.y + d.z * d.z < 1e-4f) {
        now = target;
    } else {
        const float part = std::min(std::max(dt * 6.f, 0.f), 1.f);
        now = {now.x + part * d.x, now.y + part * d.y, now.z + part * d.z};
    }
    c.effector.write(c.object, now);
    c.space.write(c.object, uint8_t(2));
}

// UTdAnimNodeIKEffectorController::TickAnim (GOG 012128C0): who holds a weapon with the left hand too. The request of each
// tick (00D0FCA0) starts the whole blend again, so the hand comes near its place quickly and then slowly.
void tick_grip(AnimTreeRuntime::Impl* im, AnimTreeRuntime::Impl::LimbControl& c) {
    if (im->grip_node < 0) return;
    auto* weapon = read_object(im->owner, im->owner_weapon);
    const bool off = !weapon || read_bool(im->nodes[size_t(im->grip_node)], im->grip_off);
    const bool holds = !off && (im->td_bot ? cached_bool(im, im->owner, "bEnableInverseKinematics")
                                           : read_byte(weapon, im->weapon_type.resolve(weapon, "WeaponType")) != 2 &&
                                                 cached_byte(im, im->owner, "WeaponAnimState") != 4);
    const float time = holds ? c.blend_in : c.blend_out;
    write_float(c.object, im->control_fields.target, holds ? 1.f : 0.f);
    write_float(c.object, im->control_fields.left, time);
    if (time <= 0.f) write_float(c.object, im->control_fields.strength, holds ? 1.f : 0.f);
}

// UAnimNodeBlendPerBone::InitAnim 00CF59D0: a mask is made from the names of its first bones, on the skeleton of the moment.
// The list in the package belongs to the body that the tree was drawn with.
void bind_masks(AnimTreeRuntime::Impl* im) {
    if (im->world->linker().profile() != GameProfile::MirrorsEdge) return;
    for (size_t ni = 0; ni < im->kinds.size(); ++ni) {
        if (im->kinds[ni] != Kind::PerBone) continue;
        Object* node = im->nodes[ni];
        std::vector<int> first;
        if (const auto* list = get_array(node, "BranchStartBoneName"); list && list->data)
            for (int32_t i = 0; i < list->num; ++i) {
                Name name;
                std::memcpy(&name, static_cast<const uint8_t*>(list->data) + size_t(i) * sizeof(Name), sizeof name);
                const auto found = im->mesh_entry->bone_by_name.find(names().str(name));
                if (found != im->mesh_entry->bone_by_name.end()) first.push_back(int(found->second));
            }
        auto bones = im->masks[ni]->set_branches(first, get_bool(node, "bOnlyJointsBelowParent"), im->mesh_entry->mesh);
        if (get_bool(node, "bForceLocalSpaceBlend")) bones.clear();
        if (!im->masks[ni]->set_body(bones, im->mesh_entry->mesh))
            im->world->note_once("mask " + node->path() + " does not fit " + im->mesh_object->path() +
                                 ": every bone mixed against its parent");
    }
}

void bind_ignored_transforms(AnimTreeRuntime::Impl* im) {
    im->ignored.clear();
    // The bones of a profile belong to the old skeleton.
    for (auto& aim : im->aims) aim.profile = -1, aim.bones.reset();
    im->weapon_pose.built.assign(im->weapon_pose.built.size(), 0);
    const auto joint = [&](const char* name) {
        const auto found = im->mesh_entry->bone_by_name.find(name);
        return found == im->mesh_entry->bone_by_name.end() ? -1 : int(found->second);
    };
    im->eye_joint = joint("EyeJoint");
    im->camera_joint = joint("CameraJoint");
    for (size_t ni = 0; ni < im->kinds.size(); ++ni) {
        if (im->kinds[ni] != Kind::IgnoreTransforms) continue;
        const auto* bones = get_array(im->nodes[ni], "BoneNames");
        if (!bones || !bones->data) continue;
        for (int32_t i = 0; i < bones->num; ++i) {
            Name name;
            std::memcpy(&name, static_cast<const uint8_t*>(bones->data) + size_t(i) * sizeof(Name), sizeof name);
            const auto& by_name = im->mesh_entry->bone_by_name;
            const auto found = by_name.find(names().str(name));
            if (found != by_name.end()) im->ignored.push_back({int(ni), size_t(found->second)});
        }
    }
}

bool bind_skeleton(AnimTreeRuntime::Impl* im, Object* mesh) {
    im->mesh_object = mesh;
    im->bind_reach = im->sampled_reach = -1.f;
    im->ball_bodies = 0;
    im->mesh_entry = nullptr;
    im->asked_bones.clear();
    im->alternate_reference = nullptr;
    if (!im->mesh_object) return false;
    if (!ensure_mesh(*im->anim_cache, im->mesh_object, &im->mesh_entry)) {
        if (!im->mesh_object->package || !im->mesh_object->package->released())
            im->world->note_once("animtree: skeletal mesh decode failed for " + im->mesh_object->path() +
                             ": " + im->mesh_entry->error);
        return false;
    }
    im->mesh_to_comp = quat_from_rot(Rot3{im->mesh_entry->mesh.rot_origin[0],
                                          im->mesh_entry->mesh.rot_origin[1],
                                          im->mesh_entry->mesh.rot_origin[2]});
    im->comp_to_mesh = Quat{-im->mesh_to_comp.x, -im->mesh_to_comp.y,
                            -im->mesh_to_comp.z, im->mesh_to_comp.w};
    im->root_motion_delta = prop(im->component, "RootMotionDelta");
    const Struct* atom_type = im->root_motion_delta ? prop_struct_type(im->root_motion_delta) : nullptr;
    im->root_motion_translation = atom_type ? atom_type->find_prop(names().make("Translation")) : nullptr;
    // CustomNPC selects the body component's alternate ref skeleton from
    // the selected Head row only when the bone counts agree.
    if (!im->owner) im->owner = find_owner(*im->world, im->component);
    im->owner_attached = im->is_me() && im->owner ? prop(im->owner, "Attached") : nullptr;
    if (get_object(im->owner, "Mesh") == im->component) {
        Object* head = get_object(im->owner, "HeadComponent");
        Object* alternate = get_object(head, "SkeletalMesh");
        MeshEntry* entry = nullptr;
        if (alternate && ensure_mesh(*im->anim_cache, alternate, &entry) &&
            entry->mesh.bones.size() == im->mesh_entry->mesh.bones.size())
            im->alternate_reference = entry;
    }
    return true;
}

// 0121BBF0, 0121A240: the list that the scripts search by name when a weapon
// comes, and the profile that holds at the start.
void list_weapon_poses(AnimTreeRuntime::Impl* im, Object* node) {
    auto& pose = im->weapon_pose;
    pose.node = node;
    pose.disabled = prop(node, "bDisable");
    pose.index = prop(node, "ActivePoseProfileIndex");
    const auto source = apt::property(node, "WeaponPoseProfiles");
    const int count = source.array().num;
    pose.profiles.assign(size_t(count), nullptr);
    pose.built.assign(size_t(count), 0);
    const auto fill = [&](const apt::Value& to, const apt::Value& from) {
        const auto name = to.field("Name"), valid = to.field("bIsValid");
        if (!name.data || !valid.data) return;
        const Name text = from.field("Name").as<Name>(PropKind::Name);
        std::memcpy(const_cast<uint8_t*>(name.data), &text, sizeof text);
        bool_set(valid.property, const_cast<uint8_t*>(valid.data),
                 from.field("AnimationSet").object() && from.field("WeaponAnimationSet").object());
    };
    Property* list = prop(node, "Profiles");
    Property* inner = list && list->pk == PropKind::Array ? prop_inner(list) : nullptr;
    if (!inner || !node->props) return;
    array_resize(*reinterpret_cast<ScriptArray*>(node->props + list->offset), count, prop_element_stride(inner));
    for (int i = 0; i < count; ++i) fill(apt::property(node, "Profiles").element(i), source.element(i));
    fill(apt::property(node, "ActivePoseProfile"), source.element(read_int(node, pose.index)));
}

void choose_next_clip(AnimTreeRuntime::Impl* im, int ni);

// The fields of an UAnimNodeSynch and of its groups.
AnimTreeRuntime::Impl::SynchNode& bind_synch_node(AnimTreeRuntime::Impl* im, size_t ni) {
    im->node_props[ni].synch_index = int(im->synch_nodes.size());
    auto& synch = im->synch_nodes.emplace_back();
    synch.groups = prop(im->nodes[ni], "Groups");
    Property* inner = prop_inner(synch.groups);
    Struct* st = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    if (!st) return synch;
    synch.master = st->find_prop(names().make("MasterNode"));
    synch.rate = st->find_prop(names().make("RateScale"));
    synch.fire_slaves = st->find_prop(names().make("bFireSlaveNotifies"));
    synch.use_shared = st->find_prop(names().make("bUseSharedMasterControlNode"));
    synch.shared_rel = st->find_prop(names().make("SharedMasterRelativePosition"));
    synch.shared_delta = st->find_prop(names().make("SharedMasterMoveDelta"));
    synch.seq_nodes = st->find_prop(names().make("SeqNodes"));
    synch.stride = prop_element_stride(inner);
    return synch;
}

bool init_runtime(AnimTreeRuntime::Impl* im) {
    if (im->init_done) {
        // The patrol factory builds its animation tree on the default body.
        // SetupTemplate can then install a different skeleton without changing
        // the graph. Rebind tracks on the simulation side, keeping live slots,
        // notify times and blends even if the pawn has never been in view.
        if (im->bot_mesh_prop) {
            Object* mesh = read_object(im->component, im->bot_mesh_prop);
            if (mesh != im->mesh_object) {
                PlanReader::settle_all();  // a waiting plan reads the masks
                im->ragdoll.reset();
                std::fill(im->sequence_entries.begin(), im->sequence_entries.end(), nullptr);
                im->planned = false;
                im->local_pose.clear();
                im->particle_bones_current = im->skinned_valid = im->has_root_motion = false;
                im->pose_pending = im->init_ok = bind_skeleton(im, mesh);
                if (im->init_ok) bind_ignored_transforms(im), bind_masks(im), bind_turn_controls(im);
            }
        }
        return im->init_ok;
    }
    im->init_done = true;
    perf::SpawnPart cost(perf::SpawnTime::Build);
    if (!im->component) return false;
    auto* asset = get_object(im->component, "SkeletalMesh");
    if (asset && asset->synthesized) {
        // Only this instance changes. The unload of the level clears it, and
        // the default stays ready for the next visit.
        asset = animtree_loaded_mesh(im->world->linker(), asset);
        im->world->set_object(im->component, "SkeletalMesh", asset);
    }
    if (!bind_skeleton(im, asset)) return false;
    if (!init_graph(im)) return false;
    bind_ignored_transforms(im);
    im->td_player = im->world->linker().profile() == GameProfile::MirrorsEdge &&
                    class_is(im->owner, "TdPlayerPawn") &&
                    (im->component == get_object(im->owner, "Mesh1p") ||
                     im->component == get_object(im->owner, "Mesh3p"));
    im->td_bot = im->world->linker().profile() == GameProfile::MirrorsEdge && class_is(im->owner, "TdBotPawn");
    if (im->td_bot) im->bot_mesh_prop = prop(im->component, "SkeletalMesh");
    const int body = !im->td_player ? 4 : im->component == get_object(im->owner, "Mesh1p") ? 1 : 2;
    im->new_poses = !(old_poses & body);
    if (!im->new_poses)
        for (auto& kind : im->selector_kinds)
            if (kind >= SelectorKind::TdAimMode) kind = SelectorKind::Script;
    bind_turn_controls(im);
    im->root_index = node_index(im, im->tree_root);
    im->sequence_lookup.sets = prop(im->component, "AnimSets");
    if (im->is_me()) {
        im->tick_tag = prop(im->component, "TickTag");
        im->pause_anims = prop(im->component, "bPauseAnims");
        im->global_scale = prop(im->component, "GlobalAnimRateScale");
        im->use_raw = prop(im->component, "bUseRawData");
        im->component_owner = prop(im->component, "Owner");
        im->force_refpose = prop(im->component, "bForceRefpose");
        im->owner_mesh = prop(im->owner, "Mesh");
        im->owner_moves = prop(im->owner, "Moves");
        im->spring_disabled = prop(im->owner, "bDisableSkelControlSpring");
        im->owner_weapon = prop(im->owner, "MyWeapon");
        im->owner_controller = prop(im->owner, "myController");
        im->player_controller = im->world->linker().find_class("Engine.PlayerController");
        if (im->player_controller) im->cinematic_mode = im->player_controller->find_prop(names().make("bCinematicMode"));
        im->pawn_controller = prop(im->owner, "Controller");
        // Both the pawn and its controller inherit Engine.Actor.Rotation.
        im->actor_rotation = prop(im->owner, "Rotation");
        im->remote_view_yaw = prop(im->owner, "RemoteViewYaw");
        im->ladder_type = prop(im->owner, "LadderType");
        im->climb_down_fast = prop(im->owner, "bClimbDownFast");
        im->climb_left_hand = prop(im->owner, "bClimbLeftHand");
        im->climb_turn_angle.resolve(array_object(read_array(im->owner, im->owner_moves), 21), "StartTurningAngle");
        im->owner_anim_controller = prop(im->owner, "myAnimationController");
        im->owner_forward = prop(im->owner, "bGoingForward");
        im->old_movement = prop(im->owner, "OldMovementState");
        im->walking_state = prop(im->owner, "CurrentWalkingState");
        im->weapon_state = prop(im->owner, "WeaponAnimState");
        im->against_wall = prop(im->owner, "AgainstWallState");
        im->dying_from_cover = prop(im->owner, "bDyingFromCover");
        bind_weapon_tree(im);
        if (class_is(im->tree_root, "AnimTree")) {
            Property* groups = prop(im->tree_root, "AnimGroups");
            Property* inner = groups && groups->pk == PropKind::Array ? prop_inner(groups) : nullptr;
            if (Struct* st = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr) {
                im->anim_groups = groups;
                im->group_name = st->find_prop(names().make("GroupName"));
                im->group_rate = st->find_prop(names().make("RateScale"));
                im->group_synch = st->find_prop(names().make("SynchMaster"));
                im->group_notify = st->find_prop(names().make("NotifyMaster"));
                im->group_stride = prop_element_stride(inner);
            }
        }
    }
    build_seq_associations(*im->anim_cache, im->component);
    for (size_t ni = 0; ni < im->nodes.size(); ++ni) {
        Object* n = im->nodes[ni];
        std::vector<Object*> ch;
        std::vector<float> w;
        read_children(n, &ch, &w);
        im->children[ni] = ch;
        im->child_indices[ni].reserve(ch.size());
        for (Object* child : ch) im->child_indices[ni].push_back(node_index(im, child));
        if ((im->td_player || im->td_bot) && im->selector_kinds[ni] >= SelectorKind::TdMovement)
            im->kinds[ni] = Kind::BlendList;
        const bool turn = im->td_player && im->new_poses && class_is(n, "TdAnimNodeTurn");
        if (turn) im->kinds[ni] = Kind::BlendList;
        NodeClass named;
        if (nodes_slow || !n->cls) {
            named.blend_times = prop(n, "BlendTimes");
            named.blend_time = prop(n, "BlendTime");
            named.child2_weight = prop(n, "Child2Weight");
            named.anim_seq_name = prop(n, "AnimSeqName");
            named.root_bone_option = prop(n, "RootBoneOption");
            named.root_rotation_option = prop(n, "RootRotationOption");
            named.root = root_props(n);
        }
        const NodeClass& row = nodes_slow || !n->cls ? named : node_fields(*im->anim_cache, n);
        im->node_props[ni].blend_times = row.blend_times;
        im->node_props[ni].blend_time = row.blend_time;
        im->node_props[ni].child2_weight = row.child2_weight;
        im->node_props[ni].anim_seq_name = row.anim_seq_name;
        im->node_props[ni].root_bone_option = row.root_bone_option;
        im->node_props[ni].root_rotation_option = row.root_rotation_option;
        im->node_props[ni].root = row.root;
        if (im->td_bot || (im->td_player && im->new_poses)) {
            if (im->kinds[ni] == Kind::Sequence) {
                im->node_props[ni].no_weapon_pose = prop(n, "bForceNoWeaponPose");
                im->node_props[ni].ignore_root_offset = prop(n, "bIgnoreRootOffset");
                im->node_props[ni].camera_delta = prop(n, "bDeltaCameraAnimation");
            }
            if (class_is(n, "TdAnimNodeWeaponPoseOffset") && get_name(n, "NodeName") == names().make("WeaponPoseOffset"))
                list_weapon_poses(im, n);
        }
        // 00D053D0 reads it for the clips of the full-body slot only.
        if (im->td_bot && get_name(n, "NodeName") == names().make("Custom_FullBody"))
            for (Object* clip : ch)
                if (const int ci = node_index(im, clip); ci >= 0)
                    im->node_props[size_t(ci)].leg_space = prop(clip, "AdjustForLegRotationSpaceHack");
        if ((im->td_bot || (im->td_player && im->new_poses)) && class_is(n, "AnimNodeAimOffset")) {
            using Source = AnimTreeRuntime::Impl::AimNode::Source;
            im->kinds[ni] = Kind::AimOffset;
            const auto source = class_is(n, "TdAnimNodeDirBone") ? Source::Legs
                : class_is(n, "TdAnimNodeLean") ? Source::Run
                : class_is(n, "TdAnimNodeLandOffset") ? Source::Land
                : get_bool(n, "bManualAim") ? Source::Script
                : get_bool(n, "bInterpolateHorizontalAiming") ? Source::Follow : Source::Angles;
            im->aims.push_back({int(ni), source, get_bool(n, "bUsePitch"), get_bool(n, "bInvertXAxis")});
            im->aims.back().from_legs = get_bool(n, "bAimSourceIsLegRotation");
            im->aims.back().speed = get_float(n, "HorizontalInterpolationSpeed");
        }
        if (im->td_player && im->new_poses && class_is(n, "TdAnimNodeRandom")) im->random_nodes.push_back(int(ni));
        if (turn) im->turns.push_back({int(ni), get_float(n, "ExtendedRegionLimit"), prop(n, "PlayingTurnAnimation")});
        im->base_weights[ni] = w;
        if (im->kinds[ni] == Kind::PerBone) {
            im->masks[ni] = std::make_unique<BoneMask>();
            auto& mask = *im->masks[ni];
            mask.weight = float_array(n, "Child2PerBoneWeight");
            for (float weight : mask.weight)
                if (!(weight >= 0.f && weight <= 1.f)) im->convex_masks = false;
            mask.sort_bones();
        }
        if (im->kinds[ni] == Kind::SkelControl) {
            im->control_strength[ni] = get_float(n, "ControlStrength", 0.0f);
            im->control_active[ni] = 0;
            if (im->td_player && im->component == get_object(im->owner, "Mesh1p") &&
                !im->mesh_entry->mesh.bones.empty() && same_name(im->mesh_entry->mesh.bones.front().name, "root") &&
                get_name(n, "ControlName") == names().make("SwingControl") &&
                get_bool(n, "bApplyRotation") && !get_bool(n, "bAddRotation") &&
                get_byte(n, "BoneRotationSpace") == 4) {
                im->swing = n;
                im->swing_strength = prop(n, "ControlStrength");
                im->swing_target = prop(n, "StrengthTarget");
                im->swing_left = prop(n, "BlendTimeToGo");
                im->swing_rotation = prop(n, "BoneRotation");
                if (get_bool(n, "bApplyTranslation") && get_bool(n, "bAddTranslation") &&
                    get_byte(n, "BoneTranslationSpace") == 1) {
                    im->swing_translation = prop(n, "BoneTranslation");
                    im->component_rotation = prop(im->component, "Rotation");
                    // SetRootOffset changes the next control's space at runtime.
                    // Both are SingleBone instances with identical field offsets.
                    auto* next = get_object(n, "NextControl");
                    if (next && next->cls == n->cls && get_name(next, "ControlName") == names().make("RootControl") &&
                        get_bool(next, "bApplyTranslation") && get_bool(next, "bAddTranslation")) {
                        im->swing_root = next;
                        im->root_translation_space = prop(next, "BoneTranslationSpace");
                    }
                }
            }
        }
        if (im->kinds[ni] == Kind::Sequence || im->kinds[ni] == Kind::Directional) {
            AnimSequenceState st;
            st.playing = get_bool(n, "bPlaying", false);
            st.looping = get_bool(n, "bLooping", false);
            st.rate = get_float(n, "Rate", 1.0f);
            st.time = get_float(n, "CurrentTime", 0.0f);
            st.prev_time = im->is_me() ? get_float(n, "PreviousTime", st.time) : st.time;
            im->seq_states[ni] = st;
            im->has_sequence[ni] = 1;
            im->node_sequence_name[ni] = get_name(n, "AnimSeqName");
        }
        if (im->is_me()) {
            auto& held = im->tick_classes[n->cls];
            if (!held) {
                std::shared_ptr<const void> made;
                auto& shared = nodes_slow || !n->cls ? made : node_class(*im->anim_cache, n).tick;
                if (!shared) shared = std::make_shared<const AnimTreeRuntime::Impl::TickProps>(n);
                held = std::static_pointer_cast<const AnimTreeRuntime::Impl::TickProps>(shared);
            }
            const auto& bindings = *held;
            im->node_props[ni].tick = &bindings;
            im->node_relevant[ni] = read_bool(n, bindings.relevant) ? 1 : 0;
            im->node_issuing_notifies[ni] = get_bool(n, "bIsIssuingNotifies", false) ? 1 : 0;
        }
    }
    bind_masks(im);
    // Build topological AnimTickArray order (parents before shared children)
    // for ME PC TickAnimNodes (0x00d1dbe0) additive weight accumulation.
    {
        const size_t ncount = im->nodes.size();
        std::vector<int> indeg(ncount, 0);
        for (size_t u = 0; u < ncount; ++u)
            for (int v : im->child_indices[u])
                if (v >= 0 && size_t(v) < ncount) ++indeg[size_t(v)];
        std::vector<int> q;
        q.reserve(ncount);
        const int root_idx = im->root_index;
        if (root_idx >= 0 && indeg[size_t(root_idx)] == 0) q.push_back(root_idx);
        for (size_t u = 0; u < ncount; ++u)
            if (int(u) != root_idx && indeg[u] == 0) q.push_back(int(u));
        im->tick_order.clear();
        im->tick_order.reserve(ncount);
        auto append = [&](size_t i) {
            im->tick_order.push_back({im->nodes[i], im->node_props[i].tick, int(i)});
        };
        std::vector<uint8_t> seen(ncount, 0);
        for (size_t head = 0; head < q.size(); ++head) {
            const int u = q[head];
            if (seen[size_t(u)]) continue;
            seen[size_t(u)] = 1;
            append(size_t(u));
            for (int v : im->child_indices[size_t(u)]) {
                if (v >= 0 && size_t(v) < ncount && --indeg[size_t(v)] == 0) q.push_back(v);
            }
        }
        for (size_t u = 0; u < ncount; ++u)
            if (!seen[u]) append(u);
    }
    if (im->is_me()) {
        for (const auto& entry : im->tick_order)
            if (im->has_sequence[size_t(entry.index)]) im->sequence_ticks.push_back(entry);
        const size_t places = im->tick_order.size();
        im->tick_place.assign(im->nodes.size(), 0);
        for (size_t place = 0; place < places; ++place) im->tick_place[size_t(im->tick_order[place].index)] = int(place);
        im->visit_all();
    }
    im->sequence_order.reserve(im->seq_states.size());
    for (size_t ni = 0; ni < im->nodes.size(); ++ni)
        if (im->has_sequence[ni]) im->sequence_order.push_back(int(ni));
    // Ground-locomotion and speed-scaled subtrees, from the cooked classes.
    for (size_t ni = 0; ni < im->nodes.size(); ++ni) {
        Object* n = im->nodes[ni];
        const std::string cn = n->cls ? names().str(n->cls->name) : std::string();
        if (cn.find("BlendByMovement") != std::string::npos)
            mark_subtree(im, n, true, false, 0.0f, 1.0f, 0);
        if (im->kinds[ni] == Kind::ScaleRate) {
            const float base = get_float(n, "BaseSpeed", 0.0f);
            const float value = get_float(n, "ScaleByValue", 1.0f);
            mark_subtree(im, n, false, true, base, value, 0);
        }
    }
    // Populate UAnimNodeSynch::Groups[g].SeqNodes (PC 0x00cf6380 -> 0x00cf2260) on ME trees.
    if (im->is_me()) {
        for (size_t ni = 0; ni < im->nodes.size(); ++ni) {
            if (im->kinds[ni] != Kind::Synch) continue;
            Object* synch_node = im->nodes[ni];
            auto& synch = bind_synch_node(im, ni);
            ScriptArray* groups = read_array(synch_node, synch.groups);
            if (!synch.stride || !groups || !groups->data || groups->num <= 0) continue;
            synch.indices.resize(size_t(groups->num));
            Property* inner = prop_inner(synch.groups);
            Struct* st = prop_struct_type(inner);
            Property* p_seq_nodes = synch.seq_nodes;
            Property* p_group_name = st->find_prop(names().make("GroupName"));
            if (!p_seq_nodes || !p_group_name) continue;
            const int stride = prop_element_stride(inner);
            std::vector<Object*> subtree_seqs;
            std::vector<uint8_t> visited(im->nodes.size(), 0);
            std::function<void(int)> collect = [&](int u) {
                if (u < 0 || size_t(u) >= im->nodes.size() || visited[size_t(u)]) return;
                visited[size_t(u)] = 1;
                if (im->has_sequence[size_t(u)]) subtree_seqs.push_back(im->nodes[size_t(u)]);
                for (int v : im->child_indices[size_t(u)]) collect(v);
            };
            if (!im->child_indices[ni].empty()) collect(im->child_indices[ni][0]);
            for (int g = 0; g < groups->num; ++g) {
                uint8_t* row = static_cast<uint8_t*>(groups->data) + size_t(g) * stride;
                Name gn;
                std::memcpy(&gn, row + p_group_name->offset, sizeof gn);
                auto* seq_arr = reinterpret_cast<ScriptArray*>(row + p_seq_nodes->offset);
                std::vector<Object*> matched;
                if (!gn.none()) {
                    for (Object* s : subtree_seqs)
                        if (get_name(s, "SynchGroupName") == gn) matched.push_back(s);
                }
                for (Object* member : matched)
                    synch.indices[size_t(g)].members.push_back(node_index(im, member));
                array_resize(*seq_arr, int32_t(matched.size()), sizeof(Object*));
                if (!matched.empty() && seq_arr->data)
                    std::memcpy(seq_arr->data, matched.data(), matched.size() * sizeof(Object*));
                for (Object* member : matched) note_reference(synch_node, member);
            }
        }
    }
    // Blend states, in a stable order.
    for (size_t ni = 0; ni < im->nodes.size(); ++ni) {
        Object* n = im->nodes[ni];
        Kind k = im->kinds[ni];
        size_t count = im->children[ni].size();
        if (count == 0) continue;
        if (k != Kind::Tree && k != Kind::BlendList && k != Kind::PerBone && k != Kind::Additive &&
            k != Kind::Crossfade && k != Kind::Blend && k != Kind::ScaleRate && k != Kind::Random && k != Kind::Slot)
            continue;
        AnimBlendState b;
        std::vector<float> targets = float_array(n, "TargetWeight");
        int active = 0;
        if (targets.size() == count) {
            active = int(std::max_element(targets.begin(), targets.end()) - targets.begin());
        } else if (im->base_weights[ni].size() == count) {
            active = int(std::max_element(im->base_weights[ni].begin(), im->base_weights[ni].end()) -
                         im->base_weights[ni].begin());
        }
        b.reset(int(count), active);
        if (targets.size() == count) {
            for (size_t i = 0; i < count; ++i) b.weight[i] = targets[i];
        } else if (im->base_weights[ni].size() == count) {
            for (size_t i = 0; i < count; ++i) b.weight[i] = im->base_weights[ni][i];
        }
        float blend = get_float(n, "BlendTimes", get_float(n, "BlendTime", 0.2f));
        if (blend < 0.0f) blend = 0.0f;
        b.blend_time = blend;
        im->blends[ni] = b;
        im->has_blend[ni] = 1;
        if (k == Kind::Random && class_is(n, "TdAnimNodeRandom")) {
            choose_next_clip(im, int(ni));  // InitAnim, 01214370
        } else if (k == Kind::Random) {
            // AliceAnimNodeRandom asks the game for a random idle variant. The
            // baked active child (AliceW_Idle_Random_1) is a playing, looping
            // sequence; child 0 is the stopped editor reference pose. The choice
            // stays fixed so a world run is reproducible.
            const int active = int(std::max_element(im->base_weights[ni].begin(),
                                                    im->base_weights[ni].end()) -
                                  im->base_weights[ni].begin());
            b.reset(int(count), active);
            im->blends[ni] = b;
            // AnimNodeRandom starts its chosen child as a looping sequence;
            // the cooked child may carry the editor's stopped/one-shot state.
            if (active >= 0 && active < int(count)) {
                Object* child = im->children[ni][size_t(active)];
                const int ci = node_index(im, child);
                if (child && ci >= 0 && (im->kinds[size_t(ci)] == Kind::Sequence ||
                              im->kinds[size_t(ci)] == Kind::Directional)) {
                    set_bool(child, "bLooping", true);
                    set_bool(child, "bPlaying", true);
                    // The sequence state was copied from the cooked properties
                    // before this start; the London idle variants are cooked
                    // stopped, so the copy must be started too.
                    if (im->has_sequence[size_t(ci)]) {
                        im->seq_states[size_t(ci)].playing = true;
                        im->seq_states[size_t(ci)].looping = true;
                        im->seq_states[size_t(ci)].time = 0.0f;
                    }
                }
            }
        }
        if (k == Kind::Crossfade || k == Kind::Blend) share_two(n, im->blends[ni]);
        if (k == Kind::Additive) {
            const float w2 = std::max(0.0f, std::min(1.0f, get_float(n, "Child2Weight", 0.0f)));
            im->blends[ni].target = 0;
            std::fill(im->blends[ni].weight.begin(), im->blends[ni].weight.end(), 0.0f);
            im->blends[ni].weight[0] = 1.0f - w2;
            if (count > 1) im->blends[ni].weight[1] = w2;
        }
    }
    // Attach the instance to the component and its nodes.
    if (!im->owner) im->owner = find_owner(*im->world, im->component);
    if (im->td_player || im->td_bot) {
        im->td_direction.forward = get_bool(im->owner, "bGoingForward", true);
        update_owner_state(im);
    } else if (im->owner) {
        const Vec3 v = cached_vec(im, im->owner, "Velocity");
        im->speed = detmath::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        im->ground_speed = detmath::sqrt(v.x * v.x + v.y * v.y);
        int m = int(cached_byte(im, im->owner, "BasicMovementState", 0));
        if (m == 0 && im->speed > 20.0f)
            m = cached_bool(im, im->owner, "bIsSprinting")
                    ? 3
                    : (requests_walk(im, im->owner) ? 1 : 2);
        im->movement = m;
    }
    // Selector nodes start on the child the pawn's state asks for; the cooked
    // TargetWeight arrays are editor state (they have EyeStaff selected, for
    // example) and would otherwise fade in a weapon the pawn does not hold.
    for (size_t ni = 0; ni < im->nodes.size(); ++ni) {
        Kind k = im->kinds[ni];
        if (k != Kind::BlendList || !im->has_blend[ni]) continue;
        const int idx = choose_child(im, int(ni));
        if (idx >= 0) {
            im->blends[ni].reset(int(im->blends[ni].child_count), idx);
            im->blends[ni].blend_time = 0.0f;
            im->blends[ni].blend_left = 0.0f;
        }
    }
    if (im->owner && get_object(im->component, "Owner") != im->owner) {
        set_object(im->component, "Owner", im->owner);
        im->cooked_component_owner = im->component->package && !im->owner->package;
    }
    set_object(im->component, "Animations", im->tree_root);
    set_object(im->component, "AnimTreeRootNode", im->tree_root);
    set_bool(im->component, "bAnimTreeInitialised", true);
    for (Object* n : im->nodes) {
        set_object(n, "SkelComponent", im->component);
        if (n->package && get_object(n, "SkelComponent") == im->component)
            im->cooked_bound_nodes.push_back(n);
    }
    int controls = 0;
    for (size_t ni = 0; ni < im->nodes.size(); ++ni)
        if (im->kinds[ni] == Kind::SkelControl) ++controls;
    if (controls > 0)
        im->world->note_once("animtree: " + std::to_string(controls) +
                             " skeleton controls (foot placement, look-at, hand placement, "
                             "single-bone) need the IK/procedural pass; their rotations are not "
                             "applied to the pose");
    im->world->note_once("animtree: the baked Bip01 root translation is kept in the pose; the "
                         "pawn's physics moves the actor and fake root motion is not applied");
    im->init_ok = true;
    return true;
}

void post_init_tree(AnimTreeRuntime::Impl* im) {
    if (im->post_init) return;
    if (!im->owner) return;
    im->post_init = true;
    Object* comp = im->component;
    im->world->event_parms(
        im->owner, "PostInitAnimTree",
        [comp](Function* fn, uint8_t* parms) {
            for (Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                if (p->pk == PropKind::Component || p->pk == PropKind::Object)
                    std::memcpy(parms + p->offset, &comp, sizeof comp);
            }
        });
}

int weapon_type(Object* owner) {
    Object* weapon = owner ? get_object(owner, "Weapon") : nullptr;
    if (!weapon || !weapon->cls) return 0;
    const std::string n = names().str(weapon->cls->name);
    if (n.find("Vorpal") != std::string::npos) return 1;
    if (n.find("HobbyHorse") != std::string::npos) return 2;
    if (n.find("EyeStaff") != std::string::npos || n.find("EyePot") != std::string::npos) return 3;
    if (n.find("Teapot") != std::string::npos) return 4;
    return 0;
}

template<class T>
T array_value(const ScriptArray* a, int i, T fallback) {
    if (!a || !a->data || i < 0 || i >= a->num) return fallback;
    T value;
    std::memcpy(&value, static_cast<const uint8_t*>(a->data) + size_t(i) * sizeof(T), sizeof(T));
    return value;
}

// UTdMove::GetAimMode, the slot 0x114 of the class: the field (011f2d70), always both arms in a jump (011f3640). On a
// ledge (011f2dd0) and on a ladder (011f30e0) the arm on the side of her view is free when she looks over that shoulder.
int move_aim_mode(AnimTreeRuntime::Impl* im, Object* move, bool view) {
    using Aim = AnimTreeRuntime::Impl::MoveAim;
    if (move && im->move_rule.cls != move->cls)
        im->move_rule = {move->cls, class_is(move, "TdMove_Jump") ? Aim::Jump : class_is(move, "TdMove_Grab") ? Aim::Ledge
                                  : class_is(move, "TdMove_Climb") ? Aim::Ladder : Aim::Field};
    const auto rule = move ? im->move_rule.aim : Aim::Field;
    if (rule == Aim::Jump) return 2;
    const int mode = read_byte(move, im->move_aim.resolve(move, "AimMode"));
    if (!view || rule == Aim::Field) return mode;
    auto& w = *im->world;
    if (rule == Aim::Ledge && w.get_byte(move, "GrabType") == 1 && !w.get_bool(move, "bSlopedLedge")) return mode;  // 011f2e90
    auto* controller = w.get_object(im->owner, "Controller");
    if (!controller) return mode;
    const float yaw = int16_t(uint32_t(w.get_rot(controller, "Rotation").yaw) - uint32_t(w.get_rot(im->owner, "Rotation").yaw));
    const float side = rule == Aim::Ledge ? w.get_float(move, "StartTurningAngle") : float(get_int(move, "StartTurningAngle"));
    return yaw > side ? 1 : yaw < -side ? 0 : mode;
}

// ATdPawn::GetAimMode (012ba920) for the view: which arms follow it. 0 the left one, 1 the right one, 2 both.
int td_view_mode(AnimTreeRuntime::Impl* im) {
    Object* pawn = im->owner;
    auto* move = array_object(read_array(pawn, im->owner_moves), int(cached_byte(im, pawn, "MovementState")));
    const int mode = move_aim_mode(im, move, true);
    if (mode != 4) return mode;
    const int arms = read_byte(pawn, im->weapon_state);
    if (arms == 3 || read_byte(pawn, im->walking_state) > 2 || heavy_weapon(im)) return 2;
    return arms == 2 || arms == 4 ? 1 : mode;
}

// USkelControlBase::TickSkelControl (D13435..D1349B).
template <class Field> void tick_strength(Object* control, Field strength, Field aim, Field blend, float dt) {
    const float left = read_float(control, blend);
    const float target = read_float(control, aim);
    const float current = read_float(control, strength);
    if (left > 0.f || current != target) {
        write_float(control, strength, left <= dt || !left ? target : current + (target - current) / left * dt);
        write_float(control, blend, left ? std::max(0.f, left - dt) : 0.f);
    }
}

// UTdSkelControlAim1p::TickSkelControl (01222D50).
void tick_arms(AnimTreeRuntime::Impl* im, float dt) {
    if (im->arm_controls.empty()) return;
    const auto& fields = im->control_fields;
    const int mode = td_view_mode(im);
    const auto move = cached_byte(im, im->owner, "MovementState");
    for (const auto& arm : im->arm_controls) {
        const float follows = mode == 2 || mode == (arm.right ? 1 : 0) ? 1.f : 0.f;
        if (read_float(arm.object, fields.strength) != follows)
            me_set_control_strength(*im->world, arm.object, follows, move == 17 || move == 63 ? .1f : .5f);
        tick_strength(arm.object, fields.strength, fields.target, fields.left, dt);
    }
}

// How the arms aim in the move of the moment: ATdPawn::GetAimMode (012ba920) without the view, or the move alone.
int td_aim_mode(AnimTreeRuntime::Impl* im, bool move_only) {
    Object* pawn = im->owner;
    const int movement = int(cached_byte(im, pawn, "MovementState"));
    auto* move = array_object(read_array(pawn, im->owner_moves), movement);
    const int mode = move_aim_mode(im, move, false);
    if (move_only || mode != 4) return mode;
    const int wall = read_byte(pawn, im->against_wall), arms = read_byte(pawn, im->weapon_state);
    int hands = arms == 1 || arms == 2 ? 1 : 4;
    if (wall == 1 || heavy_weapon(im) || arms == 3 || movement == 47) hands = 2;
    // One hand is on the wall.
    if (wall == 2) return hands == 3 ? 0 : 2;
    if (wall == 3) return hands == 2 ? 2 : 1;
    return hands;
}

// TdAnimNodeState reserves child zero for unmapped states. In particular
// WS_Unarmed is enum zero but has its own child in the right arm branch.
// GOG 0x01210960, 0x01210d40 (movement override and old-state variant).
// The tree of a weapon in her hands (AT_C1P_Weapon_Default) asks for the states of the pawn, which the weapon does not have.
void bind_weapon_tree(AnimTreeRuntime::Impl* im) {
    im->on_weapon = im->owner && apt::is_a(im->owner, "TdWeapon");
    Class* pawn = im->on_weapon ? im->world->linker().find_class("TdGame.TdPawn") : nullptr;
    if (!pawn) return;
    im->owner_weapon = pawn->find_prop(names().make("MyWeapon"));
    im->walking_state = pawn->find_prop(names().make("CurrentWalkingState"));
    im->weapon_state = pawn->find_prop(names().make("WeaponAnimState"));
}

// The pawn whose state the nodes follow, UTdAnimNodeBlendList::InitAnim (012142C0). A weapon on a socket belongs to the
// owner of the mesh that carries it (USkeletalMeshComponent::AttachComponent, 00D24E40), a loose one to its own Owner.
Object* state_pawn(AnimTreeRuntime::Impl* im) {
    if (!im->on_weapon) return im->owner;
    auto& w = *im->world;
    Object* pawn = w.get_object(w.skeletal_attachment(im->component).parent, "Owner");
    if (!pawn) pawn = w.get_object(im->owner, "Owner");
    return pawn && apt::is_a(pawn, "TdPawn") ? pawn : nullptr;
}

int td_child(AnimTreeRuntime::Impl* im, size_t ni) {
    const auto& fields = *im->node_props[size_t(ni)].tick;
    Object* n = im->nodes[ni];
    Object* pawn = state_pawn(im);
    auto anim_controller = [&] { return read_object(pawn, im->owner_anim_controller); };
    auto controller = [&] { return read_object(pawn, im->owner_controller); };
    auto state_byte = [](Object* source, ClassField& field, const char* name) {
        return read_byte(source, field.resolve(source, name));
    };
    int state = 0;
    switch (im->selector_kinds[ni]) {
    case SelectorKind::TdMovement:
        state = read_bool(n, fields.old_state) ? read_byte(pawn, im->old_movement) : im->movement;
        break;
    case SelectorKind::TdWalking: state = read_byte(pawn, im->walking_state); break;
    case SelectorKind::TdWeapon: state = read_byte(pawn, im->weapon_state); break;
    case SelectorKind::TdWeaponType:
        state = state_byte(read_object(pawn, im->owner_weapon), im->weapon_type, "WeaponType");
        break;
    case SelectorKind::TdAgainstWall: state = read_byte(pawn, im->against_wall); break;
    // AT_Cop is shared by the tutorial partner and the armed NPCs. Its
    // serialized editor weights can point at an unavailable cover clip.
    // 0x012111d0 is a boolean switch, not an enum-to-child mapping.
    case SelectorKind::TdInCover: {
        auto* anim = anim_controller();
        if (im->children[ni].size() != 2) return -1;
        return anim && (read_bool(anim, im->in_cover.resolve(anim, "bIsInCover")) ||
                        read_bool(pawn, im->dying_from_cover)) ? 0 : 1;
    }
    // 0x0120e500: only Celeste stands with her fists up, and not while a taser
    // holds her (the script's CruddyCelesteTaserTest).
    case SelectorKind::TdMeleeIdle: {
        auto* ctrl = read_object(pawn, im->pawn_controller);  // Controller, not myController
        static const Name celeste = names().make("TdAi_Celeste");
        static const Name taser = names().make("Taser"), immobile = names().make("Immobile");
        if (im->children[ni].size() != 2) return -1;
        if (!ctrl || ctrl->cls->name != celeste) return 1;
        const auto* now = im->world->vm().current_state_frame(ctrl);
        for (const Struct* in = now ? now->state : nullptr; in; in = in->super)
            if (in->name == taser || in->name == immobile) return 1;
        return 0;
    }
    // 0x01210e50..0x01210f80, 0x01211110. The controller's cover
    // assignment and the animation controller's pose are distinct.
    case SelectorKind::TdAiAnimation:
        state = state_byte(anim_controller(), im->animation_state, "AnimationState");
        break;
    case SelectorKind::TdAimNode: {
        auto* anim = anim_controller();
        if (!anim) return 0;
        state = state_byte(anim, im->aim_state, "AimState");
        break;
    }
    case SelectorKind::TdCoverDirection:
        state = state_byte(anim_controller(), im->cover_direction, "CoverDirection");
        break;
    case SelectorKind::TdCoverState: {
        auto* ctrl = controller();
        if (read_bool(ctrl, im->controller_in_cover.resolve(ctrl, "IsInCover")))
            state = state_byte(anim_controller(), im->cover_state, "CoverState");
        break;
    }
    case SelectorKind::TdCoverType: {
        auto* ctrl = controller();
        auto* cover = read_object(ctrl, im->current_cover.resolve(ctrl, "CurrentCover"));
        state = state_byte(cover, im->cover_type, "CoverType");
        break;
    }
    case SelectorKind::TdDirSwitch:
        return im->td_direction.forward || im->children[ni].size() < 2 ? 0 : 1;
    case SelectorKind::TdClimb: {
        // UTdAnimNodeClimb::TickAnim (GOG 0x01213850). Shoulder looks
        // take priority over the two sets of hand and fast descent poses.
        auto* move = array_object(read_array(pawn, im->owner_moves), 21);
        if (!move) return -1;
        auto* pc = read_object(pawn, im->pawn_controller);
        const int view = pc && pc->is_a(im->player_controller)
                             ? im->actor_rotation.read(pc, Rot3{}).yaw : read_int(pawn, im->remote_view_yaw);
        const int yaw = int16_t(uint32_t(view) - uint32_t(im->actor_rotation.read(pawn, Rot3{}).yaw));
        const int limit = read_int(move, im->climb_turn_angle.resolve(move, "StartTurningAngle"));
        if (yaw > limit) return 7;
        if (yaw < -limit) return 6;
        const int first = read_byte(pawn, im->ladder_type) == 1 ? 3 : 0;
        if (read_bool(pawn, im->climb_down_fast)) return first + 2;
        return first + (read_bool(pawn, im->climb_left_hand) ? 0 : 1);
    }
    case SelectorKind::TdBalanceWalk: {
        // GOG 0x012132b0. Only the two danger poses interrupt the
        // continuous walk blend. The fourth (crouch) input is unused.
        auto* move = array_object(read_array(pawn, im->owner_moves), 29);
        if (!move || im->children[ni].size() != 4) return -1;
        if (!read_bool(move, im->danger_mode.resolve(move, "bIsInDangerMode"))) return 1;
        const float factor = read_float(move, im->move_balance.resolve(move, "BalanceFactor"));
        return factor < 0.f ? 0 : factor > 0.f ? 2 : 1;
    }
    case SelectorKind::TdCinematic: {
        // 0x01214100, 0x0120e270. Children: Yes, No.
        auto* ctrl = read_object(pawn, im->pawn_controller);
        return im->player_controller && ctrl && ctrl->is_a(im->player_controller) && read_bool(ctrl, im->cinematic_mode) ? 0 : 1;
    }
    case SelectorKind::TdSpeed: {
        // UTdAnimNodeBlendBySpeed::CalcSpeed, GOG 0x01213ce0.
        const auto* limits = read_array(n, fields.constraints);
        if (!limits || !limits->data) return -1;
        const auto velocity = [&] {
            const Vec3 v = read_vec(pawn, im->pawn_velocity.resolve(pawn, "Velocity"));
            return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        };
        const float speed = read_bool(n, fields.average_speed)
                                ? read_float(pawn, im->pawn_speed.resolve(pawn, "AverageSpeed")) : velocity();
        return body::speed_child(speed, static_cast<const float*>(limits->data), limits->num,
                                 int(im->children[ni].size()), read_float(n, fields.down_share));
    }
    case SelectorKind::Speed: {
        // UAnimNodeBlendBySpeed::CalcSpeed, GOG 0x00ceeb90: any actor, not only a pawn.
        const auto* limits = read_array(n, fields.constraints);
        if (!limits || !limits->data || !pawn) return -1;
        const Vec3 v = read_bool(n, fields.by_acceleration)
                           ? read_vec(pawn, im->pawn_acceleration.resolve(pawn, "Acceleration"))
                           : read_vec(pawn, im->pawn_velocity.resolve(pawn, "Velocity"));
        const float speed = float(std::sqrt((double(v.x) * v.x + double(v.y) * v.y) + double(v.z) * v.z));
        return body::speed_child(speed, static_cast<const float*>(limits->data), limits->num,
                                 int(im->children[ni].size()), read_float(n, fields.down_share));
    }
    case SelectorKind::TdAimMode: state = td_aim_mode(im, read_bool(n, fields.move_mode)); break;  // 01210e80
    case SelectorKind::TdLedgeWalk: {  // 01213350
        auto* move = array_object(read_array(pawn, im->owner_moves), 30);
        const float strafe = read_float(move, im->strafe.resolve(move, "StrafeFactor"));
        return strafe > 0.f ? 0 : strafe < 0.f ? 1 : -1;
    }
    case SelectorKind::TdGrabTransfer: {  // 01211b60
        auto* move = array_object(read_array(pawn, im->owner_moves), 31);
        if (!move) return -1;
        const int hint = read_byte(move, im->transfer_hint.resolve(move, "TransferHint"));
        return hint == 1 ? 0 : hint == 2 ? 1 : 2;
    }
    default: return -1;
    }
    Property* p = fields.mapping;
    if (!p || p->pk != PropKind::Array || !n->props) return 0;
    auto* a = reinterpret_cast<const ScriptArray*>(n->props + p->offset);
    const int count = std::min(a->num, int(im->children[ni].size()) - 1);
    for (int i = 0; i < count; ++i)
        if (array_value<int32_t>(a, i, -1) == state) return i + 1;
    return 0;
}

// TdAnimNodeBlendDirectional (0x01212980) has forward/right/left and
// backward/right/left triples. The direction is normalized by |x| + |y|.
void update_td_directional(AnimTreeRuntime::Impl* im, size_t ni, bool relevant) {
    const auto& fields = *im->node_props[ni].tick;
    auto& w = im->blends[ni].weight;
    if (w.size() != 6) return;
    const auto& d = im->td_direction;
    const float side = std::clamp(d.right / (std::abs(d.right) + std::abs(d.ahead)), -.9f, .9f);
    const float seconds = read_float(im->nodes[ni], fields.interp_time);
    const float step = seconds > 0.f ? im->tick_dt / seconds : 1.f;
    float forward = relevant ? w[0] + w[1] + w[2] : (d.ahead > 0.f ? 1.f : 0.f);
    forward = std::clamp(forward + (d.forward ? step : -step), 0.f, 1.f);
    const float axes[3] = {1.f - std::abs(side), std::max(0.f, side), std::max(0.f, -side)};
    for (size_t i = 0; i < 3; ++i) {
        w[i] = axes[i] * forward;
        w[i + 3] = axes[i] * (1.f - forward);
    }
}

// TdAnimNodeBalanceBlend::TickAnim, GOG 0x012135c0. The small random
// lean belongs to this pose only. It never feeds back into the move.
void update_td_balance(AnimTreeRuntime::Impl* im, size_t ni, bool relevant) {
    const auto& fields = *im->node_props[size_t(ni)].tick;
    auto& weights = im->blends[ni].weight;
    auto* move = array_object(read_array(im->owner, im->owner_moves), 29);
    if (!move || weights.size() != 3) return;
    auto* node = im->nodes[ni];
    if (!relevant) im->world->event(node, "OnBecomeRelevant");
    const float dt = im->tick_dt;
    float target = read_float(node, fields.lean_target);
    switch (core_natives_crt_rand() % 10) {
    case 1: target += .25f; break;
    case 2: target -= .25f; break;
    default: target -= target * dt * .5f; break;
    }
    float lean = read_float(node, fields.lean);
    lean += (target - lean) * dt * .5f;
    float factor = read_float(node, fields.balance);
    factor += (read_float(move, im->move_balance.resolve(move, "BalanceFactor")) + lean - factor) * std::min(dt * 3.5f, 1.f);
    write_float(node, fields.lean_target, target);
    write_float(node, fields.lean, lean);
    write_float(node, fields.balance, factor);
    weights[0] = std::max(-factor, 0.f);
    weights[1] = 1.f - std::abs(factor);
    weights[2] = std::max(factor, 0.f);
}

void sync_td_slot_weights(Object* slot, const AnimBlendState& blend, const AnimTreeRuntime::Impl::TickProps* fields = nullptr);

// UTdAnimNodeBlendList::SetActiveMove, 01210020: the longer of the time to enter the child and the time to leave the
// other one.
float td_blend_time(const AnimTreeRuntime::Impl::TickProps& fields, Object* node, int child) {
    return std::max(array_value(read_array(node, fields.blend_in), child, .2f),
                    array_value(read_array(node, fields.blend_out), read_int(node, fields.active_child), .2f));
}

void set_td_active(AnimTreeRuntime::Impl* im, size_t ni, int child) {
    const auto& fields = *im->node_props[ni].tick;
    auto* node = im->nodes[ni];
    auto& blend = im->blends[ni];
    const int old = read_int(node, fields.active_child);
    if (child == old || child >= blend.child_count) return;
    const float seconds = td_blend_time(fields, node, child);
    blend.target = child;
    if (seconds > 0.f) blend.blend_time = blend.blend_left = seconds;
    else blend.reset(blend.child_count, child);
    write_int(node, fields.active_child, child);
}

// UTdAnimNodeGrabbing::TickAnim, 012118a0. Children 0 and 1 hang with the feet on the wall and free. A look over the
// shoulder mixes the pose at the start of the turn (2 left, 3 right) with the one at its end (4, 5).
void update_td_grab(AnimTreeRuntime::Impl* im, size_t ni, bool relevant) {
    const auto& fields = *im->node_props[ni].tick;
    auto* node = im->nodes[ni];
    auto* pawn = im->owner;
    auto& blend = im->blends[ni];
    auto* move = array_object(read_array(pawn, im->owner_moves), 3);
    if (!move || blend.child_count != 6) return;
    const int type = read_byte(move, im->grab_type.resolve(move, "GrabType"));
    const bool free = type == 1 && !read_bool(move, im->grab_sloped.resolve(move, "bSlopedLedge"));
    if (!relevant) {
        blend.reset(blend.child_count, free);
        write_int(node, fields.active_child, free);
    }
    auto* pc = read_object(pawn, im->pawn_controller);
    const int view = pc ? im->actor_rotation.read(pc, Rot3{}).yaw : read_int(pawn, im->remote_view_yaw);
    const int yaw = int16_t(uint32_t(view) - uint32_t(im->actor_rotation.read(pawn, Rot3{}).yaw));
    write_int(node, fields.turned, yaw);
    const int turn = read_byte(pawn, im->grab_turn.resolve(pawn, "CurrentGrabTurnType"));
    if (turn < 2) {
        const float seconds = type == read_byte(move, im->grab_before.resolve(move, "PreviousGrabType")) ? 0.f : .5f;
        auto* times = read_array(node, fields.blend_in);
        if (times && times->data && times->num > int(free))
            std::memcpy(static_cast<uint8_t*>(times->data) + size_t(free) * sizeof seconds, &seconds, sizeof seconds);
        set_td_active(im, ni, free);
    } else if (turn < 4) {
        const float start = read_float(move, im->grab_turn_angle.resolve(move, "StartTurningAngle"));
        const float over = std::abs(float(yaw));
        if (over <= start) return;
        if (free) return set_td_active(im, ni, 1);
        const float share = std::clamp((over - start) / (32768.f - start), 0.f, 1.f);
        const int first = yaw < 0 ? 2 : 3;
        std::fill(blend.weight.begin(), blend.weight.end(), 0.f);
        blend.weight[size_t(first)] = 1.f - share;
        blend.weight[size_t(first) + 2] = share;
        write_int(node, fields.active_child, first);
    }
}

// UTdAnimNodeGrabSlope::UpdateWeights, 01213ed0: a ledge of 45 degrees takes the right (1) or the left (2) pose whole.
void update_td_slope(AnimTreeRuntime::Impl* im, size_t ni) {
    auto& w = im->blends[ni].weight;
    if (w.size() != 3) return;
    const auto vec = [&](Property* p) { return TickOffset<PropKind::Struct>(p).read(im->owner, Vec3{}); };
    const auto wall = vec(im->wall_normal.resolve(im->owner, "MoveNormal"));
    const auto ledge = vec(im->ledge_normal.resolve(im->owner, "MoveLedgeNormal"));
    // Along the wall. The angle comes from the long sum, the side from the short one.
    const Vec3 way{wall.z * 0.f - wall.y, wall.x - wall.z * 0.f, wall.y * 0.f - wall.x * 0.f};
    const float size = float(std::abs(double(ledge.z) * way.z + double(ledge.y) * way.y + double(ledge.x) * way.x));
    const float share = std::min(float(std::asin(double(std::min(size, 1.f))) * double(1.2732395f)), 1.f);
    const float lean = ledge.z * way.z + ledge.y * way.y + ledge.x * way.x;
    w[2] = lean > 0.f ? share : 0.f;
    w[1] = lean > 0.f ? 0.f : share;
    w[0] = 1.f - w[1] - w[2];
}

// UTdAnimNodeSwing::TickAnim, 01213950: the pose follows the angle of the body under the bar.
void update_td_swing(AnimTreeRuntime::Impl* im, size_t ni) {
    auto& w = im->blends[ni].weight;
    auto* move = array_object(read_array(im->owner, im->owner_moves), 60);
    if (!move || w.size() != 3) return;
    const float angle = read_float(move, im->swing_angle.resolve(move, "SwingAngle")) * 2.f * .31830987f;
    w[0] = std::clamp(angle, 0.f, 1.f);
    w[2] = std::clamp(-angle, 0.f, 1.f);
    w[1] = std::max(1.f - w[0] - w[2], 0.f);
}

// UTdAnimNodeBlendList::TickAnim, 012117E0: some blends last longer for a slow pawn.
float blend_step(const AnimTreeRuntime::Impl* im, Object* node, const AnimTreeRuntime::Impl::TickProps& fields, float left, float dt) {
    if (!(left > 0.f) || !im->new_poses || !read_bool(node, fields.speed_blend) || !read_int(node, fields.active_child)) return dt;
    const auto v = get_vec(im->owner, "Velocity");
    return dt * std::clamp(float(std::sqrt(double(v.x) * v.x + double(v.y) * v.y)) * .01f, .1f, 1.f);
}

// UTdAnimNodeCustomBlend::TickAnim, 01214090. Its Activate writes the weights to reach, the time to reach them and how
// long they last in the node: the weights are not one child whole, so the common blend cannot take them.
void tick_custom_blend(AnimTreeRuntime::Impl* im, size_t ni, float dt) {
    const auto& fields = *im->node_props[ni].tick;
    auto* node = im->nodes[ni];
    auto& blend = im->blends[ni];
    auto* targets = read_array(node, fields.targets);
    if (!targets || !targets->data || targets->num != blend.child_count) return;
    const auto leave = [&](float seconds) {
        for (int i = 0; i < blend.child_count; ++i) {
            const float target = i ? 0.f : 1.f;
            std::memcpy(static_cast<uint8_t*>(targets->data) + size_t(i) * sizeof target, &target, sizeof target);
        }
        if (seconds == 0.f) blend.reset(blend.child_count, 0);
        write_float(node, fields.blend_left, seconds);
        write_int(node, fields.active_child, 0);
    };
    float duration = read_float(node, fields.duration);
    if (im->node_just_became_relevant[ni] && duration <= 0.f) leave(0.f);
    if (duration > 0.f) {
        duration -= dt;
        if (duration < 0.f) leave(read_float(node, fields.out_time)), duration = 0.f;
        write_float(node, fields.duration, duration);
    }
    const float left = read_float(node, fields.blend_left);
    dt = blend_step(im, node, fields, left, dt);
    if (left > 0.f)
        for (int i = 0; i < blend.child_count; ++i) {
            auto& weight = blend.weight[size_t(i)];
            const float target = array_value(targets, i, 0.f);
            weight = dt < left ? weight + (target - weight) / left * dt : target;
        }
    blend.blend_left = 0.f;
    sync_td_slot_weights(node, blend, &fields);
    if (left > 0.f) write_float(node, fields.blend_left, std::max(left - dt, 0.f));
    else write_float(node, fields.blend_left, left);
}

void update_td_selector(AnimTreeRuntime::Impl* im, size_t ni, bool relevant) {
    const auto& fields = *im->node_props[size_t(ni)].tick;
    const auto kind = im->selector_kinds[ni];
    if (kind == SelectorKind::TdGrabbing || kind == SelectorKind::TdGrabSlope || kind == SelectorKind::TdSwing) {
        if (kind == SelectorKind::TdGrabbing) update_td_grab(im, ni, relevant);
        else if (kind == SelectorKind::TdGrabSlope) update_td_slope(im, ni);
        else update_td_swing(im, ni);
        return sync_td_slot_weights(im->nodes[ni], im->blends[ni], &fields);
    }
    if (im->selector_kinds[ni] == SelectorKind::TdDirectional)
        return update_td_directional(im, ni, relevant);
    if (im->selector_kinds[ni] == SelectorKind::TdBalanceBlend)
        return update_td_balance(im, ni, relevant);
    auto& blend = im->blends[ni];
    const int child = td_child(im, ni);
    if (child < 0 || (relevant && child == blend.target)) return;
    Object* n = im->nodes[ni];
    const int old = blend.target;
    const auto* mapping = read_array(n, fields.mapping);
    // The state that chose the present child stays in the node, 01210870. A node that gained weight and was not ticked
    // before keeps an older one: its event chooses the child and does not write the state.
    const int previous = read_int(n, fields.current_enum);
    const int current = array_value<int32_t>(mapping, child - 1, 0);
    if (!relevant) {
        // OnBecomeRelevant selects the current state immediately. A custom
        // slot may have completely covered this subtree for several seconds.
        blend.reset(blend.child_count, child);
    } else if (im->selector_kinds[ni] == SelectorKind::TdSpeed || im->selector_kinds[ni] == SelectorKind::Speed) {
        blend.set_target(child, read_float(n, child < old ? fields.down_time : fields.up_time));
    } else {
        float seconds = 0.0f;
        if (read_bool(n, fields.custom_blend)) {
            // GetBlendValue of the class. At 0 the times of the node count.
            if (im->selector_kinds[ni] == SelectorKind::TdMovement) {
                // 0x01210dd0 uses the moves for the two *mapped* enums.
                const auto* moves = read_array(im->owner, im->owner_moves);
                auto duration = [&](int state) {
                    Object* move = state ? array_object(moves, state) : nullptr;
                    if (!move) return 0.f;
                    if (size_t(state) >= im->move_blend_times.size())
                        im->move_blend_times.resize(size_t(state) + 1);
                    auto& field = im->move_blend_times[size_t(state)];
                    return read_float(move, field.resolve(move, "AnimBlendTime"));
                };
                seconds = std::max(duration(previous), duration(current));
            } else if (im->selector_kinds[ni] == SelectorKind::TdAgainstWall) {
                // 0120e400: the hands leave the wall at once for a wall climb and a vault.
                constexpr uint8_t MOVE_WallClimbing = 6, MOVE_VaultOver = 9;
                const uint8_t move = cached_byte(im, im->owner, "MovementState");
                if (move == MOVE_WallClimbing || move == MOVE_VaultOver) seconds = .1f;
            } else if (im->selector_kinds[ni] == SelectorKind::TdAimNode) {
                auto* anim = read_object(im->owner, im->owner_anim_controller);  // 01211190
                seconds = read_float(anim, im->aim_blend.resolve(anim, "AimStateBlendValue"), .2f);
            }
        }
        if (seconds == 0.0f)
            seconds = std::max(array_value(read_array(n, fields.blend_in), child, 0.2f),
                               array_value(read_array(n, fields.blend_out), old, 0.2f));
        blend.set_target(child, seconds);
    }
    write_int(n, fields.active_child, child);
    if (mapping && (relevant || !read_bool(n, fields.skip_zero))) {
        write_int(n, fields.prev_enum, previous);
        write_int(n, fields.current_enum, current);
    }
}

int choose_child(AnimTreeRuntime::Impl* im, int ni) {
    const int count = int(im->children[size_t(ni)].size());
    if (count <= 0) return -1;
    auto clamp = [&](int v) { return std::max(0, std::min(count - 1, v)); };
    switch (im->selector_kinds[size_t(ni)]) {
    case SelectorKind::Movement: {
        int idx = clamp(im->movement);
        // A child with no AnimNode is not a valid target.
        for (int tries = 0; tries < count; ++tries) {
            int c = clamp(idx);
            if (im->children[size_t(ni)][size_t(c)]) return c;
            idx = idx > 0 ? idx - 1 : 2;
        }
        return 0;
    }
    case SelectorKind::WeaponType:
        return clamp(weapon_type(im->owner));
    case SelectorKind::Stance:
        return clamp(im->owner ? int(cached_byte(im, im->owner, "PawnStance", 0)) : 0);
    case SelectorKind::ClockBomb:
        return cached_bool(im, im->owner, "bClockBombCountingDown") ? 1 : 0;
    case SelectorKind::ShieldBlock:
        return cached_bool(im, im->owner, "bBlockingWithShield") ? 1 : 0;
    case SelectorKind::InLondon:
        return cached_bool(im, im->owner, "bInLondon") ? 1 : 0;
    case SelectorKind::Shrunk:
        return cached_bool(im, im->owner, "bShrinkingModeActive") ? 1 : 0;
    case SelectorKind::TeapotCharging:
        return cached_bool(im, im->owner, "bDoingTeapotCannonFireSpecialMove") ? 1 : 0;
    case SelectorKind::Slide:
        return (cached_bool(im, im->owner, "bSlidingToTarget") ||
                cached_bool(im, im->owner, "bSlideJump")) ? 1 : 0;
    case SelectorKind::Float:
        return 0;
    case SelectorKind::Script:
        return -1;  // selected by script (SetActiveChild)
    default:
        return td_child(im, size_t(ni));
    }
}

// The TdPawn stop native consults the live Children[0].Weight to scale a
// partial blend. Keep its script view in step with the pose graph.
void sync_td_slot_weights(Object* slot, const AnimBlendState& blend,
                          const AnimTreeRuntime::Impl::TickProps* fields) {
    if (fields) write_float(slot, fields->blend_left, blend.blend_left);
    else set_float(slot, "BlendTimeToGo", blend.blend_left);
    Property* array = fields ? fields->children : prop(slot, "Children");
    auto* children = read_array(slot, array);
    if (!children || !children->data || children->num != blend.child_count) return;
    Property* inner = prop_inner(array);
    Struct* type = prop_struct_type(inner);
    Property* weight = fields ? fields->child_weight : type ? type->find_prop(names().make("Weight")) : nullptr;
    if (!weight || weight->pk != PropKind::Float) return;
    const int stride = prop_element_stride(inner);
    auto* data = static_cast<uint8_t*>(children->data) + weight->offset;
    for (int i = 0; i < blend.child_count; ++i)
        std::memcpy(data + size_t(i) * stride, &blend.weight[size_t(i)], sizeof(float));
}

void set_td_slot_target(AnimTreeRuntime::Impl* im, size_t ni, int child, float seconds) {
    Object* slot = im->nodes[ni];
    auto& blend = im->blends[ni];
    // AnimNodeSlot::SetActiveChild (GOG 0x00ceff80).
    seconds *= 1.0f - blend.weight_of(child);
    if (seconds < 1.e-5f) blend.reset(blend.child_count, child);
    else blend.set_target(child, seconds);
    set_bool(slot, "bIsPlayingCustomAnim", child != 0);
    set_int(slot, "TargetChildIndex", child);
    if (auto* targets = get_array(slot, "TargetWeight")) {
        if (targets->num != blend.child_count) array_resize(*targets, blend.child_count, sizeof(float));
        for (int i = 0; i < blend.child_count; ++i) {
            const float target = i == child ? 1.f : 0.f;
            std::memcpy(static_cast<uint8_t*>(targets->data) + size_t(i) * sizeof(float), &target, sizeof target);
        }
    }
    sync_td_slot_weights(slot, blend);
}

void update_td_slot(AnimTreeRuntime::Impl* im, size_t ni) {
    const int target = im->blends[ni].target;
    if (!target) return;
    const int ci = im->child_indices[ni][size_t(target)];
    if (ci < 0 || !im->has_sequence[size_t(ci)]) return;
    auto& st = im->seq_states[size_t(ci)];
    // GOG 0x00cf32f0 starts the return to source with the clip's remaining
    // play time. Looping and explicitly held clips have a negative pending time.
    const float out = cached_float(im, im->nodes[ni], "PendingBlendOutTime", -1.0f);
    if (out < 0.0f || st.looping) return;
    const float rate = st.rate * im->global_rate;
    if (rate == 0.f) return;
    const float left = rate > 0.f ? (st.length - st.time) / rate : -st.time / rate;
    if (!st.playing || left <= out) {
        st.finishing_slot = st.playing;
        set_td_slot_target(im, ni, 0, st.playing ? left : 0.0f);
    }
}

void update_selectors(AnimTreeRuntime::Impl* im) {
    for (size_t ni = 0; ni < im->nodes.size(); ++ni) {
        Kind k = im->kinds[ni];
        if (k != Kind::BlendList && k != Kind::Random && k != Kind::Slot) continue;
        if (!im->has_blend[ni]) continue;
        AnimBlendState& b = im->blends[ni];
        if (k == Kind::Random) continue;  // fixed first child
        if (im->configured_slots[ni]) continue; // completion owns its fallback
        if (k == Kind::Slot) {
            if (im->td_pawn_slots() && !im->nodes[ni]->package) continue;
            // A dynamic slot returns to its static child when its sequence
            // ends or stops.
            if (b.target > 0) {
                const int ci = im->child_indices[ni][size_t(b.target)];
                Object* seq = node_object(im, ci);
                if (!seq || (ci >= 0 && im->has_sequence[size_t(ci)] &&
                             !im->seq_states[size_t(ci)].playing)) {
                    float out = 0.2f;
                    b.set_target(0, out);
                }
            }
            continue;
        }
        if (im->selector_kinds[ni] >= SelectorKind::TdMovement) continue;  // tick on relevance
        int idx = choose_child(im, int(ni));
        if (idx < 0) continue;
        Object* n = im->nodes[ni];
        const auto& props = im->node_props[ni];
        const float fallback = read_float(n, props.blend_time, 0.2f);
        const float blend = read_float(n, props.blend_times, fallback);
        b.set_target(idx, std::max(0.0f, blend));
    }
}

void visit_weights(AnimTreeRuntime::Impl* im, int ni, float weight, int depth) {
    if (ni < 0 || weight <= kEpsilon || depth > 64) return;
    if (im->tick_weights[size_t(ni)] >= weight - 1e-6f) return;
    im->tick_weights[size_t(ni)] = weight;
    Kind k = im->kinds[size_t(ni)];
    const auto& ch = im->child_indices[size_t(ni)];
    if (ch.empty()) return;
    switch (k) {
    case Kind::Crossfade:
    case Kind::Tree: {
        const bool has = im->has_blend[size_t(ni)] != 0;
        for (size_t i = 0; i < ch.size(); ++i) {
            float w = has ? im->blends[size_t(ni)].weight_of(int(i)) : (i == 0 ? 1.0f : 0.0f);
            visit_weights(im, ch[i], weight * w, depth + 1);
        }
        break;
    }
    case Kind::BlendList:
    case Kind::Random:
    case Kind::Blend:
    case Kind::Slot: {
        if (!im->has_blend[size_t(ni)]) break;
        AnimBlendState& blend = im->blends[size_t(ni)];
        auto& last = im->last_blend_frame[size_t(ni)];
        if (last != im->blend_tick) {
            if (im->selector_kinds[size_t(ni)] >= SelectorKind::TdMovement)
                update_td_selector(im, size_t(ni), last == im->blend_tick - 1);
            const bool td_slot = k == Kind::Slot && im->td_pawn_slots() &&
                                 !im->configured_slots[size_t(ni)] && !im->nodes[size_t(ni)]->package;
            if (td_slot) update_td_slot(im, size_t(ni));
            last = im->blend_tick;
            if (blend.blend_left > 0.f) {
                blend.tick(im->tick_dt);
                if (td_slot) sync_td_slot_weights(im->nodes[size_t(ni)], blend);
            }
        }
        for (size_t i = 0; i < ch.size(); ++i)
            visit_weights(im, ch[i], weight * blend.weight_of(int(i)), depth + 1);
        break;
    }
    case Kind::PerBone:
    case Kind::Additive:
    case Kind::ScaleRate:
        for (size_t i = 0; i < ch.size(); ++i) visit_weights(im, ch[i], weight, depth + 1);
        break;
    default:
        for (size_t i = 0; i < ch.size(); ++i)
            visit_weights(im, ch[i], weight * (i == 0 ? 1.0f : 0.0f), depth + 1);
        break;
    }
}

// AnimNotify_SlideToTarget (SPEC-W1-vorpal-slide-and-pose): sample the
// clip's RefBox translation at StartTime and EndTime without looping, take
// the difference through the mesh origin basis and arm the owner's slide
// for the raw EndTime - StartTime.
void slide_to_target_notify(AnimTreeRuntime::Impl* im, Object* seq_object, Object* notify) {
    SeqBinding* entry = nullptr;
    if (!im->world || !im->owner || !im->mesh_entry ||
        !ensure_sequence(*im->anim_cache, seq_object, nullptr, im->mesh_entry, &entry, im->world)) return;
    const SkelMesh& mesh = im->mesh_entry->mesh;
    const auto refbox = im->mesh_entry->bone_by_name.find("RefBox");
    const float start = get_float(notify, "StartTime"), end = get_float(notify, "EndTime");
    const float length = get_float(seq_object, "SequenceLength");
    Vec3 sampled{0, 0, 0};
    if (refbox != im->mesh_entry->bone_by_name.end() && size_t(refbox->second) < entry->tracks_of_bone.size()) {
        auto at = [&](float t) {
            BoneXform r = mesh.bones[size_t(refbox->second)].ref;
            for (int track : entry->tracks_of_bone[size_t(refbox->second)])
                if (size_t(track) < entry->seq.tracks.size())
                    sample_track(entry->seq.tracks[size_t(track)], t, length, false, &r.pos, &r.rot,
                                 entry->seq.basis(size_t(refbox->second)));
            return r.pos;
        };
        const Vec3 a = at(start), b = at(end);
        const Quat basis = quat_from_rot(Rot3{mesh.rot_origin[0], mesh.rot_origin[1], mesh.rot_origin[2]});
        sampled = quat_rotate(basis, Vec3{b.x - a.x, b.y - a.y, b.z - a.z});
    }
    anim_notify_slide_to_target(*im->world, im->owner, notify, sampled, end - start);
}

void dispatch_notifies(AnimTreeRuntime::Impl* im, Object* node, Object* seq_object, float from,
                       float to, float length, bool looping) {
    ScriptArray* arr = get_array(seq_object, "Notifies");
    if (!arr || !arr->data) return;
    Property* p = prop(seq_object, "Notifies");
    Property* inner = p ? prop_inner(p) : nullptr;
    Struct* ev = inner ? prop_struct_type(inner) : nullptr;
    if (!ev) return;
    const int32_t stride = prop_element_stride(inner);
    Property* time_prop = ev->find_prop(names().make("Time"));
    Property* notify_prop = ev->find_prop(names().make("Notify"));
    if (!time_prop || !notify_prop || stride <= 0) return;
    if (auto* life = im->world->particle_life(); life && life->visuals_enabled() &&
        !apt::property(im->component, "HiddenGame").flag()) {
        // Trail notifies also receive the windows after the start crossing.
        // Leave the ordinary one-shot script dispatch and its order intact.
        for (int32_t i = 0; i < arr->num; ++i) {
            const auto* entry = static_cast<const uint8_t*>(arr->data) + size_t(i)*stride;
            Object* notify = nullptr;
            std::memcpy(&notify,entry+notify_prop->offset,sizeof notify);
            if (!apt::is_a(notify,"AnimNotify_Trails")) continue;
            float start = 0;
            std::memcpy(&start,entry+time_prop->offset,sizeof start);
            if (looping && to < from) {
                life->anim_trail(notify,node,im->owner,im->component,start,from,length);
                life->anim_trail(notify,node,im->owner,im->component,start,0,to);
            } else {
                life->anim_trail(notify,node,im->owner,im->component,start,from,to);
            }
        }
    }
    auto fire_range = [&]() {
        for (int32_t i = 0; i < arr->num; ++i) {
            const uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(stride);
            float et = 0.0f;
            std::memcpy(&et, e + time_prop->offset, 4);
            if (!anim_notify_fires(et, from, to, length, looping)) continue;
            Object* notify = nullptr;
            std::memcpy(&notify, e + notify_prop->offset, sizeof notify);
            if (!notify) continue;
            Object* owner = im->owner;
            if (weapon_melee_notify(*im->world, owner, notify)) continue;
            if (alice_combo_notify(*im->world, owner, notify)) continue;
            if (alice_melee_prediction_notify(*im->world, owner, notify)) continue;
            if (notify->cls && notify->cls->path() == "Engine.AnimNotify_SlideToTarget") {
                slide_to_target_notify(im, seq_object, notify);
                continue;
            }
            if (alice_allow_facing_notify(*im->world, owner, notify)) continue;
            if (npc_native_notify(*im->world, owner, notify)) continue;
            // The PC AnimNotify_Script marker names a parameterless event on
            // the mesh owner. A notify with its own Notify method keeps the
            // ordinary script dispatch below and must only be sent once.
            if (owner && im->world->linker().profile() == GameProfile::MirrorsEdge &&
                notify->cls && notify->cls->path() == "Engine.AnimNotify_Script" &&
                !im->world->vm().find_function(notify, names().make("Notify"))) {
                const auto name = get_name(notify, "NotifyName");
                auto* fn = name.none() ? nullptr : im->world->vm().find_function(owner, name);
                if (fn && !fn->num_parms && !fn->return_prop)
                    im->world->event(owner, names().str(name).c_str());
                continue;
            }
            im->world->event_parms(notify, "Notify",
                [owner, node](Function* fn, uint8_t* parms) {
                    for (Property* q : fn->own_props) {
                        if (!(q->prop_flags & CPF_Parm) || (q->prop_flags & CPF_ReturnParm)) continue;
                        if (q->pk != PropKind::Object && q->pk != PropKind::Component) continue;
                        Object* value = same_name(names().str(q->name), "Owner") ? owner : node;
                        std::memcpy(parms + q->offset, &value, sizeof value);
                    }
                });
        }
    };
    fire_range();
}

void cache_node_sequence(AnimTreeRuntime::Impl* im, size_t ni, Name name, Object* sequence) {
    // TdMove_BotMelee.GetAnimationLenght reads AnimSeq.SequenceLength
    // synchronously in StartMove. Publish the resolved object on the live
    // sequence node as well as in the native cache, including on removal.
    auto* node = im->nodes[ni];
    if ((sequence || im->node_sequences[ni] || im->node_sequence_name[ni] != name) &&
        node && !node->package && im->world->linker().profile() == GameProfile::MirrorsEdge)
        set_object(node, "AnimSeq", sequence);
    im->node_sequence_name[ni] = name;
    im->node_sequences[ni] = sequence;
    // A notify may switch clips. Rebind the metadata with the object so
    // subsequent reads see the new clip, including on an AnimSets refresh.
    if (im->is_me()) {
        im->node_props[ni].clip = sequence ?
            &im->clip_classes.try_emplace(sequence->cls, sequence).first->second : nullptr;
    }
    im->sequence_entries[ni] = nullptr;
}

Object* sequence_for_node(AnimTreeRuntime::Impl* im, int ni) {
    Object* node = node_object(im, ni);
    Name current = read_name(node, im->node_props[size_t(ni)].anim_seq_name);
    if (im->node_sequences[size_t(ni)] &&
        im->node_sequence_name[size_t(ni)] == current)
        return im->node_sequences[size_t(ni)];
    Object* seq = find_sequence_object(im->component, current, im->anim_cache, &im->sequence_lookup);
    cache_node_sequence(im, size_t(ni), current, seq);
    return seq;
}

bool ensure_node_sequence(AnimTreeRuntime::Impl* im, int ni, Object* seq_object, SeqBinding** out) {
    if (ni >= 0 && im->sequence_entries[size_t(ni)]) {
        *out = im->sequence_entries[size_t(ni)];
        return true;
    }
    SeqBinding* entry = nullptr;
    const bool ok = ensure_sequence(*im->anim_cache, seq_object, nullptr, im->mesh_entry, &entry, im->world);
    if (ni >= 0) im->sequence_entries[size_t(ni)] = entry;
    *out = entry;
    return ok;
}

void request_configured_child(AnimTreeRuntime::Impl* im, int slot, int child, float blend) {
    im->configured_slots[size_t(slot)] = 1;
    im->blends[size_t(slot)].set_target(child, blend);
    set_int(node_object(im, slot), "ActiveChildIndex", child);
}

void configured_child_ended(AnimTreeRuntime::Impl* im, int slot, int sequence) {
    const auto& children = im->child_indices[size_t(slot)];
    Object* slot_object = node_object(im, slot);
    const int selected = get_int(slot_object, "CurrentDynamicAnimIndex");
    if (selected <= 0 || size_t(selected) >= children.size() || children[size_t(selected)] != sequence)
        return;
    const float blend_out = get_float(slot_object, "CurrentPendingBlendOutTime");
    if (double(blend_out) > kConfiguredBlendOutThreshold) {
        set_bool(slot_object, "bIsPlayingCustomAnim", false);
        request_configured_child(im, slot, 0, blend_out);
    }
}

void fire_actor_anim_end(AnimTreeRuntime::Impl* im, Object* sequence, float played, float excess) {
    im->world->event_parms(im->owner, "OnAnimEnd", [=](Function* fn, uint8_t* parms) {
        for (Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            if (p->pk == PropKind::Object || p->pk == PropKind::Component)
                std::memcpy(parms + p->offset, &sequence, sizeof sequence);
            else if (p->pk == PropKind::Float) {
                const float value = same_name(names().str(p->name), "ExcessTime") ? excess : played;
                std::memcpy(parms + p->offset, &value, sizeof value);
            }
        }
    });
}

void advance_sequences(AnimTreeRuntime::Impl* im, float dt) {
    for (int ni : im->sequence_order) {
        Object* node = im->nodes[size_t(ni)];
        AnimSequenceState& st = im->seq_states[size_t(ni)];
        const float w = im->tick_weights[size_t(ni)];
        // The four sync reads below resolve their Property once per node and
        // then re-read the object memory directly: identical values, without
        // the per-tick name lookup and property scan.
        if (!st.props_resolved) {
            st.p_playing = prop(node, "bPlaying");
            st.p_looping = prop(node, "bLooping");
            st.p_rate = prop(node, "Rate");
            st.p_time = prop(node, "CurrentTime");
            st.props_resolved = true;
        }
        st.playing = read_bool(node, st.p_playing, st.playing);
        st.looping = read_bool(node, st.p_looping, st.looping);
        const float node_rate = read_float(node, st.p_rate, 1.0f);
        st.rate = node_rate;
        if (!st.playing) st.finishing_slot = false;
        if (w <= kEpsilon && !st.finishing_slot) continue;
        Object* seq_object = sequence_for_node(im, ni);
        if (!seq_object) continue;
        SeqBinding* entry = nullptr;
        if (!ensure_node_sequence(im, ni, seq_object, &entry)) continue;
        st.length = entry->seq.length;
        if (st.length <= 0.0f) continue;
        st.clip_speed = entry->root_travel / st.length;
        bool scaled = false;
        float applied = speed_rate_enabled() ? node_rate * entry->seq.rate_scale : node_rate;
        if (im->has_scale_rate[size_t(ni)] && im->scale_rate_base[size_t(ni)] > 1e-3f) {
            // AnimNodeScaleRateBySpeed replaces the child's rate with
            // Velocity/BaseSpeed * ScaleByValue (the cooked values are
            // 290/300/230 * 1.0 on the combat strafe branches).
            float factor = im->ground_speed / im->scale_rate_base[size_t(ni)];
            factor *= im->scale_rate_value[size_t(ni)];
            applied = entry->seq.rate_scale * std::max(0.0f, std::min(4.0f, factor));
        } else if (speed_rate_enabled() && im->movement >= 1 && im->movement <= 3 &&
                   im->locomotion_nodes[size_t(ni)]) {
            applied = animtree_sequence_rate(node_rate, entry->seq.rate_scale, entry->root_travel,
                                             st.length, im->ground_speed, true, &scaled);
        }
        st.applied_rate = applied;
        st.speed_scaled = scaled;
        st.rate = applied;  // AnimSequenceState::tick adds global rate
        const float old = st.time;
        const bool ended = st.tick(dt, im->global_rate);
        float played = st.length;
        float excess = 0.0f;
        const bool config_ended = ended && im->has_configured_sequence[size_t(ni)];
        auto& configured = im->configured_sequences[size_t(ni)];
        const uint64_t playback = config_ended ? configured.playback : 0;
        if (config_ended) {
            const float rate = applied * im->global_rate;
            if (rate > 0.0f) {
                played = std::clamp((st.length - old) / rate, 0.0f, dt);
                excess = dt - played;
            }
        }
        write_float(node, st.p_time, st.time);
        if (st.playing || ended) {
            // Notifies crossed this tick (including the wrapped range).
            dispatch_notifies(im, node, seq_object, old, st.time, st.length, st.looping);
        }
        if (ended) {
            st.finishing_slot = false;
            if (config_ended && configured.playback != playback) continue;
            set_bool(node, "bPlaying", false);
            // The chosen slot processes the child end before the actor can start another clip.
            if (config_ended) configured_child_ended(im, node_index(im, configured.slot), ni);
            if (get_bool(node, "bCauseActorAnimEnd")) fire_actor_anim_end(im, node, played, excess);
        }
    }
    im->notes_done = true;
}

// --- Mirror's Edge PC v536 animation parity (ASTRA_BATCH1_SPEC §3) ----------
int me_custom_sequence_index(const AnimTreeRuntime::Impl* im, size_t ni) {
    const auto& ch = im->child_indices[ni];
    if (ch.empty()) return -1;
    const int idx = read_int(im->nodes[ni], im->node_props[ni].tick->custom_child);
    if (idx <= 0 || size_t(idx) >= ch.size()) return -1;
    const int ci = ch[size_t(idx)];
    return ci >= 0 && im->has_sequence[size_t(ci)] ? ci : -1;
}

bool me_synch_group_rate(const AnimTreeRuntime::Impl* im, Name group_name, float& out_rate) {
    if (group_name.none()) return false;
    ScriptArray* groups = read_array(im->tree_root, im->anim_groups);
    Property* p_name = im->group_name;
    Property* p_rate = im->group_rate;
    if (!groups || !groups->data || groups->num <= 0 || !p_name || !p_rate) return false;
    const int stride = im->group_stride;
    for (int i = 0; i < groups->num; ++i) {
        const uint8_t* row = static_cast<const uint8_t*>(groups->data) + size_t(i) * stride;
        Name gn;
        std::memcpy(&gn, row + p_name->offset, sizeof gn);
        if (gn == group_name) {
            std::memcpy(&out_rate, row + p_rate->offset, sizeof out_rate);
            return true;
        }
    }
    return false;
}

float me_seq_length(AnimTreeRuntime::Impl* im, int ni, Object* seq_object) {
    if (!seq_object) return 0.f;
    float len = read_float(seq_object, im->node_props[size_t(ni)].clip->length);
    if (len <= 0.f) {
        SeqBinding* entry = nullptr;
        if (ensure_node_sequence(im, ni, seq_object, &entry) && entry) len = entry->seq.length;
    }
    im->seq_states[size_t(ni)].length = len;
    return len;
}

// UAnimNodeSequence::GetGlobalPlayRate (PC 0x00d045d0).
float me_global_play_rate(AnimTreeRuntime::Impl* im, int ni) {
    Object* node = node_object(im, ni);
    if (!node) return 0.f;
    const auto& fields = *im->node_props[size_t(ni)].tick;
    float r = read_float(im->component, im->global_scale, 1.f) *
              read_float(node, fields.rate, 1.f);
    if (Object* q = sequence_for_node(im, ni)) r *= read_float(q, im->node_props[size_t(ni)].clip->rate, 1.f);
    const Name synch = read_name(node, fields.synch_group);
    float group_rate = 1.f;
    if (!synch.none() && me_synch_group_rate(im, synch, group_rate)) r *= group_rate;
    return r;
}

// UAnimNodeSequence::GetTimeLeft (PC 0x00d02d30).
float me_time_left(AnimTreeRuntime::Impl* im, int ni) {
    Object* node = node_object(im, ni);
    Object* q = node ? sequence_for_node(im, ni) : nullptr;
    if (!q) return 0.f;
    const auto& fields = *im->node_props[size_t(ni)].tick;
    const float r = me_global_play_rate(im, ni);
    if (!(r > 0.f) && !(r < 0.f)) return 0.f;
    const float len = me_seq_length(im, ni, q);
    const float t = read_float(node, fields.time, im->seq_states[size_t(ni)].time);
    return (r > 0.f) ? (std::max(len - t, 0.f) / r) : -(std::max(t, 0.f) / r);
}

// UAnimNodeSequence::GetNormalizedPosition (PC 0x00d02c90).
float me_normalized_position(AnimTreeRuntime::Impl* im, int ni) {
    Object* node = node_object(im, ni);
    Object* q = node ? sequence_for_node(im, ni) : nullptr;
    if (!q) return 0.f;
    const auto& fields = *im->node_props[size_t(ni)].tick;
    const float len = me_seq_length(im, ni, q);
    if (!(len > 0.f)) return 0.f;
    const float t = read_float(node, fields.time, im->seq_states[size_t(ni)].time);
    const float ratio = t / len;
    if (!(ratio >= 0.f)) return 0.f;
    return (ratio > 1.f) ? 1.f : ratio;
}

// UAnimNodeSequence::GetAnimPlaybackLength (PC 0x00d023d0).
float me_playback_length(AnimTreeRuntime::Impl* im, int ni) {
    Object* node = node_object(im, ni);
    Object* q = node ? sequence_for_node(im, ni) : nullptr;
    if (!q) return 0.f;
    const float r = me_global_play_rate(im, ni);
    if (r == 0.f) return 0.f;
    return me_seq_length(im, ni, q) / r;
}

void me_fire_single_notify(AnimTreeRuntime::Impl* im, Object* node, Object* notify, int key) {
    if (!notify) return;
    Object* owner = im->owner;
    if (audio_anim_notify(*im->world, owner, im->component, notify, node, key)) return;
    if (owner && notify->cls && notify->cls->path() == "Engine.AnimNotify_Script" &&
        !im->world->vm().find_function(notify, names().make("Notify"))) {
        const auto name = get_name(notify, "NotifyName");
        auto* fn = name.none() ? nullptr : im->world->vm().find_function(owner, name);
        if (fn && !fn->num_parms && !fn->return_prop)
            im->world->event(owner, names().str(name).c_str());
        return;
    }
    im->world->event_parms(notify, "Notify", [owner, node](Function* fn, uint8_t* parms) {
        for (Property* q : fn->own_props) {
            if (!(q->prop_flags & CPF_Parm) || (q->prop_flags & CPF_ReturnParm)) continue;
            if (q->pk != PropKind::Object && q->pk != PropKind::Component) continue;
            Object* value = same_name(names().str(q->name), "Owner") ? owner : node;
            std::memcpy(parms + q->offset, &value, sizeof value);
        }
    });
}

// UAnimNodeSequence::IssueNotifies (PC 0x00d02990): minimum forward distance
// scan from current time, binary64 1e-8 remaining threshold (defers exact end
// keys), sets bIsIssuingNotifies across callbacks.
void me_issue_notifies(AnimTreeRuntime::Impl* im, int ni, Object* seq_object, float delta_time) {
    Object* node = node_object(im, ni);
    if (!node || !seq_object) return;
    const auto& fields = *im->node_props[size_t(ni)].tick;
    const auto& clip = *im->node_props[size_t(ni)].clip;
    ScriptArray* arr = read_array(seq_object, clip.notifies);
    if (!arr || !arr->data || arr->num <= 0) return;
    const int32_t stride = clip.stride;
    Property* time_prop = clip.time;
    Property* notify_prop = clip.notify;
    if (!time_prop || !notify_prop || stride <= 0) return;

    const float t = read_float(node, fields.time, im->seq_states[size_t(ni)].time);
    const float len = me_seq_length(im, ni, seq_object);
    const bool looping = read_bool(node, fields.looping, im->seq_states[size_t(ni)].looping);
    const int32_t count = arr->num;

    auto key_time = [&](int32_t i) {
        float kt = 0.f;
        std::memcpy(&kt, static_cast<const uint8_t*>(arr->data) + size_t(i) * stride + time_prop->offset,
                    sizeof kt);
        return kt;
    };
    auto key_notify = [&](int32_t i) {
        Object* n = nullptr;
        std::memcpy(&n, static_cast<const uint8_t*>(arr->data) + size_t(i) * stride + notify_prop->offset,
                    sizeof n);
        return n;
    };

    int32_t best_idx = -1;
    float best_dist = 3.3999999521443642e+38f;  // 0x7F7FC99E
    for (int32_t i = 0; i < count; ++i) {
        float dist = key_time(i) - t;
        if (dist < 0.f) {
            if (!looping) continue;
            dist += len;
        }
        if (dist < best_dist) {
            best_dist = dist;
            best_idx = i;
        }
    }
    if (best_idx < 0) return;

    im->node_issuing_notifies[size_t(ni)] = 1;
    write_bool(node, fields.issuing, true);
    float remaining = delta_time - best_dist;
    int32_t idx = best_idx;
    int32_t safety = count * 4 + 4;
    while (double(remaining) > 1e-8 && safety-- > 0) {
        if (Object* notify = key_notify(idx)) {
            if (apt::is_a(notify, "AnimNotify_Trails")) {
                if (auto* life = im->world->particle_life(); life && life->visuals_enabled() &&
                    !apt::property(im->component, "HiddenGame").flag()) {
                    life->anim_trail(notify, node, im->owner, im->component, key_time(idx), t,
                                     t + delta_time);
                }
            } else {
                me_fire_single_notify(im, node, notify, idx);
            }
        }
        // Re-check array validity after script callbacks.
        arr = read_array(seq_object, clip.notifies);
        if (!arr || !arr->data || arr->num != count) break;
        const int32_t next = (idx + 1) % count;
        if (next == 0 && !looping) break;
        const float cur_kt = key_time(idx);
        const float next_kt = key_time(next);
        const float step = (next == 0) ? ((next_kt + len) - cur_kt) : (next_kt - cur_kt);
        remaining -= step;
        idx = next;
    }
    im->node_issuing_notifies[size_t(ni)] = 0;
    write_bool(node, fields.issuing, false);
}

Object* me_resolve_td_pawn_owner(AnimTreeRuntime::Impl* im, Object* node,
                                 const AnimTreeRuntime::Impl::TickProps& fields) {
    Object* pawn = read_object(node, fields.pawn);
    if (pawn) return pawn;
    if (!im->component) return nullptr;
    Object* owner = read_object(im->component, im->component_owner);
    if (!owner) owner = im->owner;
    if (!owner) return nullptr;
    if (apt::is_a(owner, "TdPawn")) {
        write_object(node, fields.pawn, owner);
        return owner;
    }
    if (apt::is_a(owner, "TdWeapon")) {
        Object* w_owner = get_object(owner, "Owner");
        if (w_owner && apt::is_a(w_owner, "TdPawn")) {
            write_object(node, fields.pawn, w_owner);
            return w_owner;
        }
    }
    return nullptr;
}

// UTdAnimNodeSequence::ScalePlayRateBySpeed (PC 0x01210200).
float me_td_scale_rate(AnimTreeRuntime::Impl* im, Object* node, Object* td_pawn,
                       const AnimTreeRuntime::Impl::TickProps& fields) {
    const float sign = read_bool(node, fields.inverse) ? -1.f : 1.f;
    const float rmin = read_float(node, fields.rate_min, 0.f);
    const float rmax = read_float(node, fields.rate_max, 2.f);
    auto clamp_rate = [&](float v) {
        if (v < rmin) v = rmin;
        if (rmax < v) v = rmax;
        return v;
    };
    const float base = read_float(node, fields.base_speed, 0.f);
    if (!read_bool(node, fields.scale_speed) || !td_pawn || !(double(base) > 0.0001))
        return clamp_rate(sign);
    const uint8_t type = read_byte(node, fields.scale_type);
    const Vec3 vel = read_vec(td_pawn, im->pawn_velocity.resolve(td_pawn, "Velocity"));
    float speed = 0.f;
    if (type == 2) {
        speed = vel.z;
    } else if (type == 3) {
        speed = read_float(td_pawn, im->pawn_speed.resolve(td_pawn, "AverageSpeed"));
    } else if (type == 4) {
        speed = float(std::sqrt(double(vel.x) * double(vel.x) + double(vel.y) * double(vel.y)));
    } else {
        const float dir_sign = read_bool(td_pawn, im->pawn_forward.resolve(td_pawn, "bGoingForward"), true) ? 1.f : -1.f;
        speed = float(std::fabs(std::sqrt(double(vel.x) * double(vel.x) +
                                          double(vel.y) * double(vel.y)))) * dir_sign;
    }
    const float scale = read_float(node, fields.scale_value, 1.f);
    return clamp_rate(((speed / base) * scale) * sign);
}

void end_turn(AnimTreeRuntime::Impl* im, int clip);
void end_random_clip(AnimTreeRuntime::Impl* im, int clip);

// UAnimNodeSequence::OnAnimEnd (0x00d028d0) + UTdAnimNodeSequence::OnAnimEnd (0x0120e040).
void me_on_anim_end(AnimTreeRuntime::Impl* im, int ni, float played, float excess) {
    Object* node = node_object(im, ni);
    if (!node) return;
    const auto& fields = *im->node_props[size_t(ni)].tick;
    if (read_bool(node, fields.force_refpose) &&
        read_int(im->component, im->force_refpose) == 0) {
        write_int(im->component, im->force_refpose, 1);
    }
    if (read_bool(node, fields.actor_end) && im->owner)
        fire_actor_anim_end(im, node, played, excess);
    if (!im->turns.empty()) end_turn(im, ni);
    if (!im->random_nodes.empty()) end_random_clip(im, ni);
    if (fields.td_sequence && read_bool(node, fields.loop_notify)) {
        auto& st = im->seq_states[size_t(ni)];
        st.playing = true;
        st.time = excess;
        write_bool(node, fields.playing, true);
        write_float(node, fields.time, excess);
    }
}

// UAnimNodeSequence::AdvanceBy (0x00d02fb0) + UTdAnimNodeSequence::AdvanceBy (0x012101b0).
void me_advance_by(AnimTreeRuntime::Impl* im, int ni, float delta, float dt, bool allow_notifies) {
    Object* node = node_object(im, ni);
    if (!node || delta == 0.f || dt == 0.f) return;
    const auto& fields = *im->node_props[size_t(ni)].tick;
    Object* q = sequence_for_node(im, ni);
    if (!q) return;
    auto& st = im->seq_states[size_t(ni)];
    if (fields.td_sequence && allow_notifies) {
        Object* td_pawn = read_object(node, fields.pawn);
        if (im->component && im->owner && td_pawn) {
            Property* mesh = td_pawn == im->owner && im->owner_mesh ? im->owner_mesh :
                im->pawn_mesh.resolve(td_pawn, "Mesh");
            if (im->component != read_object(td_pawn, mesh)) allow_notifies = false;
        }
    }
    const float old_t = read_float(node, fields.time, st.time);
    st.time = old_t;
    const float len_before = me_seq_length(im, ni, q);
    if (allow_notifies && std::fabs(delta) > 0.f && !read_bool(node, fields.no_notifies)) {
        const Name synch = read_name(node, fields.synch_group);
        const float w = im->tick_weights[size_t(ni)] > 0.f ? im->tick_weights[size_t(ni)] : 0.f;
        const bool synch_rel = !synch.none() && im->node_relevant[size_t(ni)] != 0;
        if (synch_rel || w >= read_float(node, fields.notify_threshold, 0.f)) {
            if (delta < 0.f) {
                const float saved = st.time;
                st.time = len_before - saved;
                write_float(node, fields.time, st.time);
                me_issue_notifies(im, ni, q, std::fabs(delta));
                st.time = saved;
                write_float(node, fields.time, saved);
            } else {
                me_issue_notifies(im, ni, q, delta);
            }
            q = im->node_sequences[size_t(ni)];
            if (!q) return;
        }
    }
    const float raw = read_float(node, fields.time, st.time) + delta;
    st.time = raw;
    write_float(node, fields.time, raw);
    const float len = me_seq_length(im, ni, q);
    const bool looping = read_bool(node, fields.looping, st.looping);
    st.looping = looping;
    if (raw > len) {
        if (looping) {
            st.time = len > 0.f ? detmath::fmod(raw, len) : 0.f;
            write_float(node, fields.time, st.time);
            return;
        }
        const float extra = (raw - len) / (delta / dt);
        st.time = len;
        st.playing = false;
        write_float(node, fields.time, len);
        write_bool(node, fields.playing, false);
        me_on_anim_end(im, ni, dt - extra, extra);
    } else if (raw < 0.f) {
        if (looping) {
            st.time = len > 0.f ? detmath::fmod(raw, len) : 0.f;
            if (st.time < 0.f) st.time += len;
            write_float(node, fields.time, st.time);
            return;
        }
        // Reverse non-loop excess remains signed negative (0x00d031b8..de).
        const float extra = float(double(raw) / std::fabs(double(delta) / double(dt)));
        st.time = 0.f;
        st.playing = false;
        write_float(node, fields.time, 0.f);
        write_bool(node, fields.playing, false);
        me_on_anim_end(im, ni, dt + extra, extra);
    }
}

// UAnimNodeSequence::TickAnim (0x00d02850) + UTdAnimNodeSequence::TickAnim (0x01220550).
void me_tick_sequence(AnimTreeRuntime::Impl* im, int ni, float dt, float weight) {
    Object* node = node_object(im, ni);
    if (!node) return;
    const auto& fields = *im->node_props[size_t(ni)].tick;
    auto& st = im->seq_states[size_t(ni)];
    const bool is_td = fields.td_sequence;
    Object* td_pawn = is_td ? me_resolve_td_pawn_owner(im, node, fields) : nullptr;
    if (is_td) {
        if (read_bool(node, fields.snap)) {
            const float acc = read_float(node, fields.unsnapped, 0.f);
            st.time = acc;
            write_float(node, fields.time, acc);
        }
        if (read_bool(node, fields.scale_speed)) {
            const float r = me_td_scale_rate(im, node, td_pawn, fields);
            st.rate = r;
            write_float(node, fields.rate, r);
        }
    }
    const Name synch = read_name(node, fields.synch_group);
    if (synch.none()) {
        st.playing = read_bool(node, fields.playing, st.playing);
        st.looping = read_bool(node, fields.looping, st.looping);
        st.time = read_float(node, fields.time, st.time);
        st.prev_time = st.time;
        write_float(node, fields.previous, st.prev_time);
        if (st.playing) {
            if (Object* q = sequence_for_node(im, ni)) {
                const float g = read_float(im->component, im->global_scale, 1.f);
                const float rs = read_float(q, im->node_props[size_t(ni)].clip->rate, 1.f);
                const float nr = read_float(node, fields.rate, 1.f);
                st.rate = nr;
                st.applied_rate = nr * rs;
                const float delta = (((g * rs) * nr) * dt);
                me_advance_by(im, ni, delta, dt, !read_bool(im->component, im->use_raw));
            }
        }
    }
    if (is_td) {
        if (read_bool(node, fields.full_playback) && weight > 0.f) {
            const float prev_t = read_float(node, fields.previous, st.prev_time);
            const float cur_t = read_float(node, fields.time, st.time);
            if (0.05f > prev_t && cur_t > 0.05f && td_pawn) {
                const uint8_t locks = read_byte(td_pawn, im->pawn_locks.resolve(td_pawn, "AnimLockRefCount"));
                im->world->set_byte(td_pawn, "AnimLockRefCount", uint8_t(locks + 1));
                write_bool(node, fields.locked, true);
            }
            if (0.95f > prev_t && cur_t > 0.95f) {
                if (td_pawn && read_bool(node, fields.locked)) {
                    const uint8_t locks = read_byte(td_pawn, im->pawn_locks.resolve(td_pawn, "AnimLockRefCount"));
                    im->world->set_byte(td_pawn, "AnimLockRefCount", uint8_t(locks - 1));
                }
                write_bool(node, fields.locked, false);
            }
        }
        if (read_bool(node, fields.snap)) {
            constexpr float kSnapStep = 0.03333333507180214f;  // 0x3D088889 (1/30)
            const float cur_t = read_float(node, fields.time, st.time);
            write_float(node, fields.unsnapped, cur_t);
            const float snapped = float(std::floor(double(cur_t) / double(kSnapStep)) *
                                        double(kSnapStep));
            st.time = snapped;
            write_float(node, fields.time, snapped);
        }
    }
}

void me_sync_blend_targets(Object* node, const AnimBlendState& blend, Property* target_weight) {
    if (auto* targets = read_array(node, target_weight)) {
        if (targets->num != blend.child_count)
            array_resize(*targets, blend.child_count, sizeof(float));
        if (targets->data) {
            for (int i = 0; i < blend.child_count; ++i) {
                const float tw = (i == blend.target) ? 1.f : 0.f;
                std::memcpy(static_cast<uint8_t*>(targets->data) + size_t(i) * sizeof(float), &tw,
                            sizeof tw);
            }
        }
    }
}

// UAnimNodeSlot::SetActiveChild (PC 0x00ceff80): maps invalid child to 0, scales
// requested blend by (1 - selected.Weight), snaps to 0 only below 1e-5f, writes
// child weights immediately iff seconds == 0, never skips same-target retarget.
void me_set_slot_target(AnimTreeRuntime::Impl* im, size_t ni, int child, float requested) {
    const auto& fields = *im->node_props[ni].tick;
    Object* slot = im->nodes[ni];
    auto& blend = im->blends[ni];
    if (child < 0 || child >= blend.child_count) child = 0;
    float seconds = (1.f - blend.weight_of(child)) * requested;
    if (seconds < 1.e-5f) seconds = 0.f;
    blend.target = child;
    blend.blend_time = seconds;
    blend.blend_left = seconds;
    me_sync_blend_targets(slot, blend, fields.targets);
    write_int(slot, fields.target_child, child);
    write_float(slot, fields.blend_left, seconds);
    if (seconds == 0.f) {
        std::fill(blend.weight.begin(), blend.weight.end(), 0.f);
        if (child < blend.child_count) blend.weight[size_t(child)] = 1.f;
        sync_td_slot_weights(slot, blend, &fields);
    }
}

// UAnimNodeBlend::TickAnim, 0x00cee0d0: the share of the second child goes to its target in a straight line.
void me_step_blend(Object* node, AnimBlendState& blend, float dt, const AnimTreeRuntime::Impl::TickProps& fields) {
    if (blend.child_count != 2) return;
    const float left = read_float(node, fields.blend_left);
    float share = read_float(node, fields.share);
    if (left != 0.f) {
        const float target = read_float(node, fields.share_target), way = target - share;
        const bool on_the_way = double(std::fabs(way)) > .0001 && left > dt;
        share = on_the_way ? way / left * dt + share : target;
        write_float(node, fields.share, share);
        write_float(node, fields.blend_left, on_the_way ? left - dt : 0.f);
    }
    if (blend.weight[1] == share) return;
    share_two(node, blend);
    blend.blend_left = read_float(node, fields.blend_left);
    sync_td_slot_weights(node, blend, &fields);
    blend.blend_left = 0.f;
}

void set_blend_target(Object* node, AnimBlendState& blend, const AnimTreeRuntime::Impl::TickProps& fields, float target, float seconds) {
    const float share = target >= 0.f ? std::min(target, 1.f) : 0.f;
    write_float(node, fields.share_target, share);
    if (seconds <= 0.f) {
        write_float(node, fields.share, share);
        share_two(node, blend);
        blend.blend_left = 0.f;
        sync_td_slot_weights(node, blend, &fields);
    }
    write_float(node, fields.blend_left, seconds);
}

void me_step_linear_blend(Object* node, AnimBlendState& blend, float dt,
                          const AnimTreeRuntime::Impl::TickProps& fields) {
    const float remaining = blend.blend_left;
    if (!(remaining > 0.f)) return;
    if (dt >= remaining) {
        for (int i = 0; i < blend.child_count; ++i)
            blend.weight[size_t(i)] = (i == blend.target) ? 1.f : 0.f;
        blend.blend_left = 0.f;
    } else {
        for (int i = 0; i < blend.child_count; ++i) {
            const float tw = (i == blend.target) ? 1.f : 0.f;
            blend.weight[size_t(i)] += ((tw - blend.weight[size_t(i)]) / remaining) * dt;
        }
        blend.blend_left = remaining - dt;
    }
    sync_td_slot_weights(node, blend, &fields);
}

// 00CEED00, 00CEED60: a place in a group, from 0 to 1. The PC works it out in 53 bits and rounds it once, at the end.
float group_place(double place) {
    const float part = float(std::fmod(place, 1.0));
    return part < 0.f ? part + 1.f : part;
}

// 00CEEDB0: the clip a group follows and the clip that may fire its marks. The second stays from tick to tick; another
// member takes its place only with a larger weight. The first is chosen again on each tick, unless it is an
// always-slave: the PC tests that flag the wrong way round, and its result is what the game shows.
std::pair<int, int> group_masters(AnimTreeRuntime::Impl* im, const std::vector<int>& members, uint8_t* row) {
    const auto fields = [im](int ni) -> const auto& { return *im->node_props[size_t(ni)].tick; };
    const auto flag = [&](int ni, const auto& bit, bool preset = false) {
        return read_bool(im->nodes[size_t(ni)], bit, preset);
    };
    const auto plays = [im](int ni) { return im->node_relevant[size_t(ni)] && sequence_for_node(im, ni); };
    const auto weight = [im](int ni) { return ni < 0 ? 0.f : im->tick_weights[size_t(ni)]; };
    const auto kept = [&](Property* place) {
        Object* node = nullptr;
        std::memcpy(&node, row + place->offset, sizeof node);
        for (int ni : members)
            if (node && im->nodes[size_t(ni)] == node) return plays(ni) ? ni : -1;
        return -1;
    };
    const auto keep = [&](Property* place, int ni) {
        Object* node = ni < 0 ? nullptr : im->nodes[size_t(ni)];
        std::memcpy(row + place->offset, &node, sizeof node);
        if (node) note_reference(im->tree_root, node);
    };
    int synch = kept(im->group_synch), notify = kept(im->group_notify);
    if (synch >= 0 && (!flag(synch, fields(synch).force_slave) || !flag(synch, fields(synch).synchronize, true))) synch = -1;
    if (notify >= 0 && flag(notify, fields(notify).no_notifies)) notify = -1;

    constexpr float kFull = 0.9999899864196777f;  // 01C555F8
    if (synch < 0 || notify < 0 || weight(synch) < kFull || weight(notify) < kFull ||
        !flag(synch, fields(synch).force_master)) {
        int forced = -1;
        for (int ni : members) {
            if (!plays(ni)) continue;
            const auto& f = fields(ni);
            const float w = weight(ni);
            if (flag(ni, f.synchronize, true)) {
                if (w > weight(forced) && flag(ni, f.force_master)) forced = ni;
                if (w > weight(synch) && !flag(ni, f.force_slave)) synch = ni;
            }
            if (w > weight(notify) && !flag(ni, f.no_notifies)) notify = ni;
        }
        if (forced >= 0) synch = forced;
    }
    keep(im->group_synch, synch);
    keep(im->group_notify, notify);
    return {synch, notify};
}

// UAnimTree::UpdateAnimGroups (PC 0x00cf17f0).
void me_tick_anim_groups(AnimTreeRuntime::Impl* im, float dt) {
    if (read_bool(im->component, im->pause_anims)) return;
    ScriptArray* groups = read_array(im->tree_root, im->anim_groups);
    Property* p_name = im->group_name;
    Property* p_rate = im->group_rate;
    if (!groups || !groups->data || groups->num <= 0 || !p_name || !p_rate || !im->group_synch || !im->group_notify) return;
    const int stride = im->group_stride;
    const float global_scale = read_float(im->component, im->global_scale, 1.f);
    const bool allow_notifies = !read_bool(im->component, im->use_raw);

    // Snapshot one group at a time: advancing it can change later memberships.
    std::vector<int> members;
    members.swap(im->group_members);  // Keep the scratch buffer local across callbacks.
    for (int g = 0; g < groups->num; ++g) {
        uint8_t* row = static_cast<uint8_t*>(groups->data) + size_t(g) * stride;
        Name group_name;
        float group_rate = 1.f;
        std::memcpy(&group_name, row + p_name->offset, sizeof group_name);
        std::memcpy(&group_rate, row + p_rate->offset, sizeof group_rate);
        if (group_name.none()) continue;

        members.clear();
        for (const auto& entry : im->sequence_ticks)
            if (read_name(entry.node, entry.fields->synch_group) == group_name)
                members.push_back(entry.index);
        if (members.empty()) continue;

        const auto [synch_master, notify_master] = group_masters(im, members, row);
        const float group_scale = (global_scale * group_rate) * dt;
        if (synch_master < 0) {
            for (int ni : members) {
                Object* node = im->nodes[size_t(ni)];
                const auto& fields = *im->node_props[size_t(ni)].tick;
                auto& s = im->seq_states[size_t(ni)];
                s.playing = read_bool(node, fields.playing, s.playing);
                s.time = read_float(node, fields.time, s.time);
                s.prev_time = s.time;
                write_float(node, fields.previous, s.prev_time);
                if (!s.playing) continue;
                if (Object* q = sequence_for_node(im, ni)) {
                    const float rs = read_float(q, im->node_props[size_t(ni)].clip->rate, 1.f);
                    const float nr = read_float(node, fields.rate, 1.f);
                    me_advance_by(im, ni, (rs * nr) * group_scale, dt,
                                  allow_notifies && ni == notify_master);
                }
            }
            continue;
        }

        Object* mnode = im->nodes[size_t(synch_master)];
        const auto& master_fields = *im->node_props[size_t(synch_master)].tick;
        auto& ms = im->seq_states[size_t(synch_master)];
        ms.playing = read_bool(mnode, master_fields.playing, ms.playing);
        ms.time = read_float(mnode, master_fields.time, ms.time);
        ms.prev_time = ms.time;
        write_float(mnode, master_fields.previous, ms.prev_time);
        Object* mq = sequence_for_node(im, synch_master);
        const float master_delta = (read_float(mq, im->node_props[size_t(synch_master)].clip->rate, 1.f) *
                                    read_float(mnode, master_fields.rate, 1.f)) * group_scale;
        if (ms.playing) me_advance_by(im, synch_master, master_delta, dt, allow_notifies && synch_master == notify_master);
        mq = sequence_for_node(im, synch_master);
        const float mlen = mq ? me_seq_length(im, synch_master, mq) : 0.f;
        const float mtime = read_float(mnode, master_fields.time, ms.time);
        const float phase =
            (mlen > 0.f) ? group_place(double(mtime) / mlen - read_float(mnode, master_fields.synch_offset, 0.f)) : 0.f;

        for (int ni : members) {
            if (ni == synch_master) continue;
            Object* node = im->nodes[size_t(ni)];
            const auto& fields = *im->node_props[size_t(ni)].tick;
            auto& s = im->seq_states[size_t(ni)];
            s.playing = read_bool(node, fields.playing, s.playing);
            s.time = read_float(node, fields.time, s.time);
            s.prev_time = s.time;
            write_float(node, fields.previous, s.prev_time);
            Object* q = sequence_for_node(im, ni);
            if (!q) continue;
            const float len = me_seq_length(im, ni, q);
            if (read_bool(node, fields.synchronize, true) && len > 0.f) {
                const float target = group_place(double(phase) + read_float(node, fields.synch_offset, 0.f)) * len;
                float diff = float(std::fmod(double(target) - s.time, double(len)));
                if (diff * master_delta < 0.f) diff += (diff < 0.f) ? len : -len;
                me_advance_by(im, ni, diff, dt, allow_notifies && ni == notify_master);
            } else if (s.playing) {
                const float rs = read_float(q, im->node_props[size_t(ni)].clip->rate, 1.f);
                const float nr = read_float(node, fields.rate, 1.f);
                me_advance_by(im, ni, (rs * nr) * group_scale, dt,
                              allow_notifies && ni == notify_master);
            }
        }
    }
    members.swap(im->group_members);
}

// 00CF6330: the bones of the active profile. SetActiveProfileByName follows the
// weapon of the policeman.
void bind_aim(AnimTreeRuntime::Impl* im, AnimTreeRuntime::Impl::AimNode& aim, int profile) {
    aim.profile = profile;
    aim.stretch = 0.f;
    auto bones = std::make_shared<std::vector<AimBone>>();
    aim.bones = bones;
    Object* node = im->nodes[size_t(aim.node)];
    Object* model = get_object(node, "TemplateNode");
    const auto entry = apt::property(model ? model : node, "Profiles").element(profile);
    const auto range = [&](const char* name, float (&out)[2]) {
        const auto pair = entry.field(name);
        out[0] = pair.field("X").as<float>(PropKind::Float);
        out[1] = pair.field("Y").as<float>(PropKind::Float);
    };
    range("HorizontalRange", aim.across);
    range("VerticalRange", aim.up);
    const auto parts = entry.field("AimComponents");
    const auto& mesh = im->mesh_entry->mesh;
    std::vector<const uint8_t*> poses(mesh.bones.size());
    std::vector<uint8_t> wanted(mesh.bones.size());
    for (int i = 0; i < parts.array().num; ++i) {
        const auto part = parts.element(i);
        if (!i) {
            static const char* const names[3][3] = {{"LD", "LC", "LU"}, {"CD", "CC", "CU"}, {"RD", "RC", "RU"}};
            for (int x = 0; x < 3; ++x)
                for (int y = 0; y < 3; ++y) {
                    const auto pose = part.field(names[x][y]);
                    if (!pose.data) return;
                    im->aim_layout.pose[x][y] = int(pose.data - part.data);
                    im->aim_layout.turn = int(pose.field("Quaternion").data - pose.data);
                    im->aim_layout.move = int(pose.field("Translation").data - pose.data);
                }
        }
        const auto& by_name = im->mesh_entry->bone_by_name;
        const auto bone = by_name.find(names().str(part.field("BoneName").as<Name>(PropKind::Name)));
        if (bone == by_name.end() || poses[size_t(bone->second)]) continue;  // 0x00cf5cf0: the first of a name counts
        float furthest = 0.f;
        for (const auto& column : im->aim_layout.pose)
            for (const int pose : column) {
                Vec3 move{};
                std::memcpy(&move, part.data + pose + im->aim_layout.move, sizeof move);
                furthest = std::max(furthest, std::sqrt(move.x * move.x + move.y * move.y + move.z * move.z));
            }
        aim.stretch += furthest;
        poses[size_t(bone->second)] = part.data;
        wanted[size_t(bone->second)] = 1;
    }
    std::vector<int16_t> slot(mesh.bones.size(), -1);
    for (size_t b = mesh.bones.size(); b-- > 1;)
        if (wanted[b] && mesh.bones[b].parent >= 0) wanted[size_t(mesh.bones[b].parent)] = 1;
    for (size_t b = 0; b < mesh.bones.size(); ++b) {
        if (!wanted[b]) continue;
        const int parent = mesh.bones[b].parent;
        slot[b] = int16_t(bones->size());
        bones->push_back({uint16_t(b), parent >= 0 && size_t(parent) < b ? slot[size_t(parent)] : int16_t(-1), poses[b]});
    }
}

// Where a policeman's body points: from his legs to his chest, and up or down.
// FInterpTo of the PC program, 01171a70. It arrives within a hundredth, the one of the scripts within a tenth of that.
float interp_to(float from, float to, float dt, float speed) {
    if (speed == 0.f || from == to) return from;
    const double left = double(to) - double(from);
    return left * left < .0001 ? to : float(left * std::clamp(dt * speed, 0.f, 1.f) + from);
}

void tick_aim(AnimTreeRuntime::Impl* im, int ni, float dt) {
    using Source = AnimTreeRuntime::Impl::AimNode::Source;
    auto found = std::find_if(im->aims.begin(), im->aims.end(), [&](const auto& a) { return a.node == ni; });
    if (found == im->aims.end() || !im->owner) return;
    auto& aim = *found;
    // Only the lean remembers its last value. The others are read when they are used.
    if (!im->node_relevant[size_t(ni)] && aim.source != Source::Run) return;
    Object* node = im->nodes[size_t(ni)];
    Object* pawn = im->owner;
    auto& w = *im->world;
    const auto quarter = [](int angle) { return float(int16_t(angle)) / 16384.f; };
    const auto turned = w.get_rot(pawn, "Rotation");
    Object* ai = w.get_object(pawn, "Controller");
    const bool aims = ai && apt::is_a(ai, "TdAIController");
    // A body without a controller keeps the pitch of its last view.
    const auto want = aims ? w.get_rot(ai, "AimingRotation") : ai ? w.get_rot(ai, "Rotation")
        : Rot3{int(w.get_byte(pawn, "RemoteViewPitch")) << 8, turned.yaw, 0};
    // A policeman who fires from his cover aims from the direction of the cover, which his body does not follow.
    const auto body = [&] {
        constexpr uint8_t EAimState_Cover = 2;
        auto* anim = aims ? read_object(pawn, im->owner_anim_controller) : nullptr;
        if (anim && read_byte(anim, im->aim_state.resolve(anim, "AimState")) == EAimState_Cover)
            if (auto* cover = read_object(ai, im->current_cover.resolve(ai, "CurrentCover"))) {
                const auto way = w.get_vec(cover, "Direction");
                int32_t rotation[3];
                vector_to_rot(&way.x, rotation);
                return std::pair{Rot3{rotation[0], rotation[1], 0}, true};
            }
        return std::pair{turned, false};
    };
    switch (aim.source) {
    case Source::Legs: {
        // 01212E30. The pitch of an aiming policeman is not made relative to his body.
        const auto whole = [&](const char* name) { return apt::property(pawn, name).as<int32_t>(PropKind::Int); };
        const int low = whole("GoBackLegAngleLimitMin"), high = whole("GoBackLegAngleLimitMax");
        const int legs = std::min(std::max(int(int16_t(whole("LegRotation") - turned.yaw)), low), high);
        const float limit = w.get_byte(pawn, "MovementState") == 15 ? .7f : 1.f;
        aim.x = std::clamp(float(legs) / float(std::max(legs >= 0 ? high : std::abs(low), 1)), -limit, limit);
        aim.y = aim.pitch ? quarter(want.pitch - (aims ? 0 : turned.pitch)) : 0.f;
        if (aim.invert) aim.x = -aim.x;
        break;
    }
    case Source::Run: {
        // 012100B0, he leans into a curve and against a slope.
        const float to = w.get_float(pawn, "CurveSteepness");
        aim.steepness = interp_to(aim.steepness, to, dt, 7.f);
        aim.x = -aim.steepness;
        aim.y = -.04f * w.get_float(pawn, "InterpolatedSlope");
        break;
    }
    case Source::Script: {
        const auto at = apt::property(node, "Aim");
        aim.x = at.field("X").as<float>(PropKind::Float);
        aim.y = at.field("Y").as<float>(PropKind::Float);
        break;
    }
    case Source::Follow: {
        // 01212040 asks the angle once a tick, 01211E50 goes there in two steps: the PC reads the aim twice.
        if (ai) {
            const auto [from, covered] = body();
            const bool legs = aim.from_legs && !covered;
            aim.wanted = quarter(want.yaw - (legs ? apt::property(pawn, "LegRotation").as<int32_t>(PropKind::Int) : from.yaw));
        }
        for (int step = 0; step < 2; ++step) aim.value = interp_to(aim.value, aim.wanted, dt, aim.speed);
        aim.x = aim.value;
        aim.y = apt::property(node, "Aim").field("Y").as<float>(PropKind::Float);
        break;
    }
    case Source::Land: {
        // 01213A50. The script gives the strength once. She dips, comes back up a little too far, then settles.
        const float landed = apt::property(node, "Landed").as<float>(PropKind::Float);
        if (!aim.landing) {
            if (landed <= 0.f) break;
            aim.landing = true;
            aim.value = 0.f;
        }
        constexpr float quarter_turn = 1.5707963705062866f;
        const auto seconds = [&](const char* name) { return apt::property(node, name).as<float>(PropKind::Float); };
        const float into = seconds("LandInto"), out = seconds("LandOut"), over = seconds("LandOverlap");
        const float size = seconds("OverlapSize");
        const float time = aim.value += dt;
        if (time < into) aim.y = landed * detmath::sin(time / into * quarter_turn);
        else if (time - into < out) aim.y = landed * (1.f - detmath::sin((time - into) / out * quarter_turn) * (size + 1.f));
        else if (time - into - out < over)
            aim.y = landed * (detmath::sin((time - into - out) / over * quarter_turn) - 1.f) * size;
        else {
            aim.y = 0.f;
            aim.landing = false;
            write_float(node, prop(node, "Landed"), 0.f);
        }
        break;
    }
    case Source::Angles: {  // 01211E50
        const auto from = ai ? body().first : Rot3{0, turned.yaw, 0};
        aim.x = quarter(want.yaw - from.yaw);
        aim.y = quarter(want.pitch - from.pitch);
        break;
    }
    }
    const int profile = apt::property(node, "CurrentProfileIndex").as<int32_t>(PropKind::Int);
    if (profile != aim.profile) bind_aim(im, aim, profile);
}

void turn_to_child(AnimTreeRuntime::Impl* im, int ni, int child) {
    set_td_active(im, size_t(ni), child);
    me_sync_blend_targets(im->nodes[size_t(ni)], im->blends[size_t(ni)], im->node_props[size_t(ni)].tick->targets);
}

// UAnimNodeSequence::PlayAnim(false, 1, 0) on a child that no pawn listens to.
void play_child_once(AnimTreeRuntime::Impl* im, int clip) {
    Object* node = im->nodes[size_t(clip)];
    const auto& fields = *im->node_props[size_t(clip)].tick;
    auto& state = im->seq_states[size_t(clip)];
    state.playing = true;
    state.looping = false;
    state.time = state.prev_time = 0.f;
    write_bool(node, fields.playing, true);
    write_bool(node, fields.looping, false);
    write_float(node, fields.rate, state.rate = 1.f);
    write_float(node, fields.time, 0.f);
    write_float(node, fields.previous, 0.f);
}
// 01214B80: Faith stands and looks away. Past the outer limit she steps with a clip of 45 or 90 degrees, and her
// legs follow at the pace of that clip. (A policeman also steps past the inner limit, after a wait.)
void tick_turn(AnimTreeRuntime::Impl* im, int ni, float dt, float weight) {
    const auto found = std::find_if(im->turns.begin(), im->turns.end(), [&](const auto& t) { return t.node == ni; });
    if (found == im->turns.end()) return;
    auto& turn = *found;
    auto& w = *im->world;
    Object* pawn = im->owner;
    const Property* field = prop(pawn, "LegRotation");
    int legs = read_int(pawn, field);
    const bool playing = read_bool(im->nodes[size_t(ni)], turn.playing);
    if (playing && weight > .1f && get_object(pawn, "Mesh") == im->component)  // 012134E0
        write_int(pawn, field, legs = int16_t(legs + ue_trunc(turn.legs_per_second * dt)));
    const float angle = float(int16_t(w.get_rot(pawn, "Rotation").yaw - legs)) * (360.f / 65536.f);
    if (playing || std::fabs(angle) <= turn.extended) return;
    // 012133D0
    const int child = angle < 0.f ? 2 : 4;
    const int clip = im->child_indices[size_t(ni)][size_t(child)];
    Object* sequence = clip >= 0 && im->has_sequence[size_t(clip)] ? sequence_for_node(im, clip) : nullptr;
    const float length = sequence ? me_seq_length(im, clip, sequence) : 0.f;
    if (length <= 0.f) return;
    write_bool(im->nodes[size_t(ni)], turn.playing, true);
    turn.legs_per_second = (angle < 0.f ? -16384.f : 16384.f) / length;
    turn_to_child(im, ni, child);
    play_child_once(im, clip);
}

// UTdAnimNodeRandom::ChooseNextAnimation, 012122A0. A clip that has turns left stays. Otherwise the chances of the children
// share one draw, and the chosen one draws how many more times it plays.
void choose_next_clip(AnimTreeRuntime::Impl* im, int ni) {
    Object* node = im->nodes[size_t(ni)];
    const auto& fields = *im->node_props[size_t(ni)].tick;
    const auto& children = im->child_indices[size_t(ni)];
    const auto info = apt::property(node, "RandomInfo");
    const int known = info.array().num, count = std::min(int(children.size()), known);
    if (children.empty()) return;
    const auto loops = [&](int n, const char* name) -> uint8_t& { return *const_cast<uint8_t*>(info.element(n).field(name).data); };
    int active = read_int(node, fields.active_child);
    if (active >= 0 && active < known && loops(active, "LoopCount")) {
        --loops(active, "LoopCount");
    } else if (count > 0) {
        const auto chance = [&](int n) { return info.element(n).field("Chance").as<float>(PropKind::Float); };
        float total = 0.f;
        for (int n = 0; n < count; ++n) total = chance(n) + total;
        const float share = 1.f / total;
        float drawn = float(core_natives_crt_rand()) * (1.f / 32767.f);
        int next = 0;
        while (next < count - 1 && drawn > chance(next) * share) drawn -= chance(next++) * share;
        const int least = loops(next, "LoopCountMin"), most = loops(next, "LoopCountMax");
        loops(next, "LoopCount") = uint8_t(most > least ? int(core_natives_crt_rand()) % (most - least + 1) + least : least);
        turn_to_child(im, ni, next);
        active = read_int(node, fields.active_child);
    }
    if (active < 0 || active >= int(children.size()) || !read_bool(node, prop(node, "bCallPlayOnChild"))) return;
    if (const int clip = children[size_t(active)]; clip >= 0 && im->has_sequence[size_t(clip)]) play_child_once(im, clip);
}

// UTdAnimNodeRandom::OnChildAnimEnd, 01212210. The clip that is over starts once more, so it moves on while it fades out.
void end_random_clip(AnimTreeRuntime::Impl* im, int clip) {
    for (const int ni : im->random_nodes) {
        Object* node = im->nodes[size_t(ni)];
        const int active = read_int(node, im->node_props[size_t(ni)].tick->active_child);
        const auto& children = im->child_indices[size_t(ni)];
        if (active < 0 || active >= int(children.size()) || read_bool(node, prop(node, "bRunOnce"))) continue;
        if (children[size_t(active)] != clip) continue;
        if (read_bool(node, prop(node, "bCallPlayOnChild"))) play_child_once(im, clip);
        choose_next_clip(im, ni);
    }
}

// 01213540: the step is over, she stands again.
void end_turn(AnimTreeRuntime::Impl* im, int clip) {
    for (auto& turn : im->turns) {
        const int active = im->blends[size_t(turn.node)].target;
        if (!active || im->child_indices[size_t(turn.node)][size_t(active)] != clip) continue;
        write_bool(im->nodes[size_t(turn.node)], turn.playing, false);
        turn_to_child(im, turn.node, 0);
    }
}

float aim_stretch(const AnimTreeRuntime::Impl* im, int ni) {
    for (const auto& aim : im->aims)
        if (aim.node == ni) return aim.stretch;
    return 0.f;
}

struct PoseReach { float distance; bool discard_root; };

// UAnimNodeBlendBase::GetBoneAtoms (PC 0x00cfd770): a child from here on is the whole pose, one up to there is left out.
constexpr float kWholeChild = 0.99999f, kFaintChild = 1e-5f;
struct BlendShare {
    int whole = -1, counted = 0;
};
BlendShare blend_share(const AnimBlendState& blend, size_t children) {
    BlendShare share;
    for (size_t i = 0; i < children && share.whole < 0; ++i) {
        const float weight = blend.weight_of(int(i));
        share.counted += weight > kFaintChild;
        if (weight >= kWholeChild) share.whole = int(i);
    }
    return share;
}

// What a finished pose adds to another one: a whole bone, and the whole movement of its root however few clips have one.
void add_pose(const AnimTreeRuntime::Impl* im, const PoseAcc& pose, float weight, PoseAcc* acc) {
    for (size_t b = 0; b < pose.weight.size(); ++b) {
        const auto bone = pose.bone(b, im->reference(b));
        acc->add_bone(b, bone.pos, bone.rot, weight);
    }
    for (const auto& leaf : pose.leaves) acc->leaf(leaf.first) += leaf.second * weight;
    if (!(pose.root_weight > 0.f)) return;
    const float whole = 1.f / pose.root_weight;
    acc->add_root({pose.root_delta.x * whole, pose.root_delta.y * whole, pose.root_delta.z * whole}, pose.root_yaw * whole, weight);
}
void eval_pose(AnimTreeRuntime::Impl* im, PoseScratch& scratch, int ni, float weight, PoseAcc* acc, int depth,
               PoseReach* reach);

// Where an aim node points inside its profile, false when it leaves the pose alone.
bool aim_of(const AnimTreeRuntime::Impl* im, int ni, AimPose& out) {
    const auto found = std::find_if(im->aims.begin(), im->aims.end(), [&](const auto& a) { return a.node == ni; });
    out.at[0] = found->x;
    out.at[1] = found->y;
    const float* const ranges[2] = {found->across, found->up};
    for (int i = 0; i < 2; ++i) {
        const float range = ranges[i][out.at[i] > 0.f];
        if (range != 0.f) out.at[i] /= std::fabs(range);
        out.at[i] = std::clamp(out.at[i], -1.f, 1.f);
    }
    if (!found->bones || found->bones->empty() ||
        (std::fabs(out.at[0]) < 1e-4f && std::fabs(out.at[1]) < 1e-4f)) return false;
    out.bones = found->bones;
    out.stretch = found->stretch;
    return true;
}

void eval_aim(AnimTreeRuntime::Impl* im, PoseScratch& scratch, int ni, int child, float weight, PoseAcc* acc, int depth) {
    AimPose aim;
    if (!aim_of(im, ni, aim)) {
        eval_pose(im, scratch, child, weight, acc, depth, nullptr);
        return;
    }
    auto& pose = scratch.acquire(im->mesh_entry->mesh.bones.size());
    eval_pose(im, scratch, child, 1.f, &pose, depth, nullptr);
    aim.apply(im->aim_layout, im->reference_mesh(), nullptr, pose, im->aim_bones);
    add_pose(im, pose, weight, acc);
}

float child2_weight(const AnimTreeRuntime::Impl* im, int ni);

// UAnimNodeSynch::TickAnim (PC 0x00cf2480) + UpdateMasterNodeForGroup (0x00cefa60)
// + GetRelativePosition (0x00ceed00).
void me_tick_synch_node(AnimTreeRuntime::Impl* im, size_t ni, float dt, float w) {
    Object* node = im->nodes[ni];
    const auto& ch = im->child_indices[ni];
    if (im->node_relevant[ni]) {
        for (size_t c = 0; c < ch.size(); ++c)
            if (ch[c] >= 0) im->give_weight(ch[c], (c == 0 ? 1.f : 0.f) * w);
    }
    auto& synch = im->synch_nodes[size_t(im->node_props[ni].synch_index)];
    ScriptArray* groups = read_array(node, synch.groups);
    if (!groups || !groups->data || groups->num <= 0 || !synch.seq_nodes || !synch.master || !synch.rate)
        return;
    // SeqNodes and MasterNode are writable by script. Check identity before
    // using an index, including after a notify that changes the group.
    auto resolve = [&](Object* object, int& index) {
        if (node_object(im, index) != object) index = node_index(im, object);
        return index;
    };

    constexpr float kKeepMasterWeight = 0.9999899864196777f;  // 0x01c555f8 (1 - 1e-5)
    for (int g = 0; g < groups->num; ++g) {
        uint8_t* row = static_cast<uint8_t*>(groups->data) + size_t(g) * synch.stride;
        auto* seq_arr = reinterpret_cast<const ScriptArray*>(row + synch.seq_nodes->offset);
        Object* master = nullptr;
        std::memcpy(&master, row + synch.master->offset, sizeof master);
        if (size_t(g) >= synch.indices.size()) synch.indices.resize(size_t(groups->num));
        auto member_index = [&](int k, Object* member) {
            auto& members = synch.indices[size_t(g)].members;
            if (size_t(k) >= members.size()) members.resize(size_t(seq_arr->num), -1);
            return resolve(member, members[size_t(k)]);
        };
        auto weight = [&](Object* member, int index) {
            return index < 0 ? get_float(member, "NodeTotalWeight") :
                read_float(member, im->node_props[size_t(index)].tick->weight);
        };
        int m_ni = resolve(master, synch.indices[size_t(g)].master);
        float best_w = master ? weight(master, m_ni) : 0.f;
        if (!master || !(best_w >= kKeepMasterWeight)) {
            if (seq_arr && seq_arr->data && seq_arr->num > 0) {
                auto* const* ptrs = static_cast<Object* const*>(seq_arr->data);
                for (int k = 0; k < seq_arr->num; ++k) {
                    Object* cand = ptrs[k];
                    if (!cand) continue;
                    const int ci = member_index(k, cand);
                    if (ci < 0 ? get_bool(cand, "bForceAlwaysSlave") :
                        read_bool(cand, im->node_props[size_t(ci)].tick->force_slave)) continue;
                    const float cw = weight(cand, ci);
                    if (cw >= best_w) {
                        master = cand;
                        m_ni = ci;
                        best_w = cw;
                    }
                }
            }
            std::memcpy(row + synch.master->offset, &master, sizeof master);
            note_reference(node, master);
        }
        if (!master) continue;
        synch.indices[size_t(g)].master = m_ni;
        Object* mq = m_ni >= 0 ? sequence_for_node(im, m_ni) : nullptr;
        if (!mq) continue;
        float group_rate = 1.f;
        std::memcpy(&group_rate, row + synch.rate->offset, sizeof group_rate);
        const bool use_shared = synch.use_shared && bool_get(synch.use_shared, row + synch.use_shared->offset);
        const bool fire_slaves = synch.fire_slaves && bool_get(synch.fire_slaves, row + synch.fire_slaves->offset);
        float shared_delta = 0.f;
        if (synch.shared_delta) std::memcpy(&shared_delta, row + synch.shared_delta->offset, sizeof shared_delta);
        float shared_rel = 0.f;
        if (synch.shared_rel) std::memcpy(&shared_rel, row + synch.shared_rel->offset, sizeof shared_rel);

        const auto& master_fields = *im->node_props[size_t(m_ni)].tick;
        auto& ms = im->seq_states[size_t(m_ni)];
        const float old_t = read_float(master, master_fields.time, ms.time);
        ms.time = old_t;
        const float rate_scale = read_float(mq, im->node_props[size_t(m_ni)].clip->rate, 1.f);
        const float move_delta = (rate_scale * read_float(master, master_fields.rate, 1.f) * group_rate) * dt;
        ms.playing = read_bool(master, master_fields.playing, ms.playing);
        if (ms.playing) {
            ms.prev_time = old_t;
            write_float(master, master_fields.previous, old_t);
            const float step = use_shared ? shared_delta : move_delta;
            me_advance_by(im, m_ni, step, dt, true);
            if (synch.shared_delta) std::memcpy(row + synch.shared_delta->offset, &move_delta, sizeof move_delta);
        }
        Object* master_after = nullptr;
        std::memcpy(&master_after, row + synch.master->offset, sizeof master_after);
        if (master_after != master) continue;
        const float cur_t = read_float(master, master_fields.time, ms.time);
        if (!(cur_t != old_t)) continue;
        mq = sequence_for_node(im, m_ni);
        const float mlen = mq ? me_seq_length(im, m_ni, mq) : 0.f;
        if (!(mlen > 0.f)) continue;
        const float rel_pos =
            use_shared ? shared_rel : group_place(double(cur_t) / mlen - read_float(master, master_fields.synch_offset, 0.f));
        if (synch.shared_rel) std::memcpy(row + synch.shared_rel->offset, &rel_pos, sizeof rel_pos);
        if (!seq_arr || !seq_arr->data || seq_arr->num <= 0) continue;
        auto* const* ptrs = static_cast<Object* const*>(seq_arr->data);
        for (int k = 0; k < seq_arr->num; ++k) {
            Object* slave = ptrs[k];
            if (!slave || slave == master) continue;
            const int s_ni = member_index(k, slave);
            Object* sq = s_ni >= 0 ? sequence_for_node(im, s_ni) : nullptr;
            if (!sq) continue;
            const float slen = me_seq_length(im, s_ni, sq);
            if (!(slen > 0.f)) continue;
            const auto& slave_fields = *im->node_props[size_t(s_ni)].tick;
            auto& ss = im->seq_states[size_t(s_ni)];
            const float cur_s = read_float(slave, slave_fields.time, ss.time);
            ss.time = cur_s;
            const float target = group_place(double(rel_pos) + read_float(slave, slave_fields.synch_offset, 0.f)) * slen;
            float diff = float(std::fmod(double(target) - cur_s, double(slen)));
            if (diff * move_delta < 0.f) diff += (diff < 0.f) ? slen : -slen;
            ss.prev_time = cur_s;
            write_float(slave, slave_fields.previous, cur_s);
            me_advance_by(im, s_ni, diff, dt, fire_slaves);
        }
    }
}

#if ME_HOST_CHECKS
// ME_CHECK_ANIM_NODES=1: reads each node that the walk passes over.
struct NodeCheck {
    const bool on = std::getenv("ME_CHECK_ANIM_NODES") != nullptr;
    unsigned long long passed = 0, visited = 0, wrong = 0;
    void skipped(AnimTreeRuntime::Impl* im, size_t from, size_t to) {
        if (!on) return;
        visited += to < im->tick_order.size();
        for (; from < to; ++from) {
            const auto& entry = im->tick_order[from];
            const auto& fields = *entry.fields;
            const size_t i = size_t(entry.index);
            const float weight = read_float(entry.node, fields.weight, -1.f);
            uint32_t bits;
            std::memcpy(&bits, &weight, sizeof bits);
            ++passed;
            if (!bits && im->weight_acc[i] == 0.f && im->tick_weights[i] == 0.f && !im->node_relevant[i] &&
                !im->node_just_became_relevant[i] && !read_bool(entry.node, fields.just_relevant) &&
                read_bool(entry.node, fields.skip_zero)) continue;
            if (!wrong++) std::fprintf(stderr, "ME_CHECK_ANIM_NODES passes over a node with work: %s\n",
                                       entry.node->path().c_str());
        }
    }
    ~NodeCheck() {
        if (on) std::printf("ME_CHECK_ANIM_NODES passed=%llu visited=%llu wrong=%llu\n", passed, visited, wrong);
    }
} node_check;
#endif

// USkeletalMeshComponent::TickAnimNodes (PC 0x00d1dbe0, loop at 0x00d1dc40).
void me_tick_anim_nodes(AnimTreeRuntime::Impl* im, float dt) {
    ++im->pc_tick_tag;
    write_int(im->component, im->tick_tag, int32_t(im->pc_tick_tag));
    std::fill(im->weight_acc.begin(), im->weight_acc.end(), 0.f);
    // A notify can inspect weights of nodes later in tick_order.
    std::fill(im->tick_weights.begin(), im->tick_weights.end(), 0.f);
    const int root_idx = im->root_index;
    if (root_idx >= 0) im->give_weight(root_idx, 1.f);
    const bool paused = read_bool(im->component, im->pause_anims);
    constexpr float kPcEps = 1.e-5f;  // 0x3727C5AC

    for (size_t place = 0;; ++place) {
        const size_t from = place;
        if (im->skip_zero_seen != im->world->skip_zero_stores()) {
            im->skip_zero_seen = im->world->skip_zero_stores();
            im->visit_all();
        }
        if (!idle_nodes_slow) place = im->next_due(from);
#if ME_HOST_CHECKS
        node_check.skipped(im, from, place);
#endif
        if (place >= im->tick_order.size()) break;
        const auto& entry = im->tick_order[place];
        const int ni = entry.index;
        const size_t i = size_t(ni);
        Object* node = entry.node;
        const auto& fields = *entry.fields;
        const float acc = im->weight_acc[i];
        im->weight_acc[i] = 0.f;
        const float w = (1.f >= acc) ? acc : 1.f;
        im->node_just_became_relevant[i] = 0;
        im->tick_weights[i] = w;
        write_float(node, fields.weight, w);

        const bool was_rel = im->node_relevant[i] != 0;
        bool lost = false;
        if (!was_rel && w > kPcEps) {
            // +14c (00CEC560) runs before bRelevant is set. A clip that comes
            // back plays from its start, and a stride cycle from the phase
            // given by the move (OverrideSynchPosOffset). The native selectors
            // below read node_just_became_relevant instead.
            if (fields.td_sequence) im->world->event(node, "OnBecomeRelevant");
            im->node_relevant[i] = 1;
            im->node_just_became_relevant[i] = 1;
            write_bool(node, fields.relevant, true);
            write_bool(node, fields.just_relevant, true);
        } else if (was_rel && kPcEps >= w) {
            // +150 (00CEC590, sequence 00CEC860) runs before bRelevant is
            // cleared. A slot can lose weight while its clip is still playing.
            im->world->event(node, "OnCeaseRelevant");
            im->node_relevant[i] = 0;
            lost = true;
            write_bool(node, fields.relevant, false);
            write_bool(node, fields.just_relevant, false);
        } else {
            write_bool(node, fields.just_relevant, false);
        }

        if (!im->node_relevant[i] && !lost && read_bool(node, fields.skip_zero)) {
            if (acc == 0.f) im->tick_due[place] = 0;
            continue;
        }
        if (paused && !read_bool(node, fields.tick_paused)) continue;

        im->node_tick_tag[i] = im->pc_tick_tag;
        write_int(node, fields.tag, int32_t(im->pc_tick_tag));

        const Kind k = im->kinds[i];
        const auto& ch = im->child_indices[i];
        switch (k) {
        case Kind::Crossfade:
        case Kind::Tree: {
            if (im->node_relevant[i]) {
                const bool has = im->has_blend[i] != 0;
                for (size_t c = 0; c < ch.size(); ++c) {
                    if (ch[c] < 0) continue;
                    const float cw = has ? im->blends[i].weight_of(int(c)) : (c == 0 ? 1.f : 0.f);
                    im->give_weight(ch[c], cw * w);
                }
            }
            break;
        }
        case Kind::Slot: {
            if (im->has_blend[i]) {
                auto& blend = im->blends[i];
                if (read_bool(node, fields.custom_playing)) {
                    const int seq_ni = me_custom_sequence_index(im, i);
                    Object* q = seq_ni >= 0 ? sequence_for_node(im, seq_ni) : nullptr;
                    if (!q) {
                        write_bool(node, fields.custom_playing, false);
                        me_set_slot_target(im, i, 0, 0.f);
                    } else {
                        const float pending = read_float(node, fields.pending_out, -1.f);
                        if (pending >= 0.f) {
                            const float left = me_time_left(im, seq_ni);
                            if (pending >= left) {
                                write_bool(node, fields.custom_playing, false);
                                me_set_slot_target(im, i, 0, left);
                            }
                        }
                    }
                }
                me_step_linear_blend(node, blend, dt, fields);
                if (im->node_relevant[i]) {
                    for (size_t c = 0; c < ch.size(); ++c)
                        if (ch[c] >= 0) im->give_weight(ch[c], blend.weight_of(int(c)) * w);
                }
            }
            break;
        }
        case Kind::Blend: {
            if (!im->has_blend[i]) break;
            auto& blend = im->blends[i];
            me_step_blend(node, blend, dt, fields);
            if (im->node_relevant[i])
                for (size_t c = 0; c < ch.size(); ++c)
                    if (ch[c] >= 0) im->give_weight(ch[c], blend.weight_of(int(c)) * w);
            break;
        }
        case Kind::BlendList:
        case Kind::Random: {
            if (im->has_blend[i]) {
                auto& blend = im->blends[i];
                if (im->selector_kinds[i] == SelectorKind::TdClimb || im->selector_kinds[i] == SelectorKind::TdBalanceWalk)
                    update_td_selector(im, i, true);  // no event of these classes chooses the child at once
                else if (im->node_relevant[i] && im->selector_kinds[i] >= SelectorKind::TdMovement)
                    update_td_selector(im, i, !im->node_just_became_relevant[i]);
                if (im->node_relevant[i] && !im->turns.empty()) tick_turn(im, ni, dt, w);
                if (im->selector_kinds[i] == SelectorKind::TdCustomBlend) tick_custom_blend(im, i, dt);
                me_step_linear_blend(node, blend, blend_step(im, node, fields, blend.blend_left, dt), fields);
                if (im->node_relevant[i]) {
                    for (size_t c = 0; c < ch.size(); ++c)
                        if (ch[c] >= 0) im->give_weight(ch[c], blend.weight_of(int(c)) * w);
                }
            }
            break;
        }
        case Kind::PerBone:
            // 00CEE220: the second child gets its share of the mask, not the whole of it.
            if (im->node_relevant[i])
                for (size_t c = 0; c < ch.size(); ++c)
                    if (ch[c] >= 0) im->give_weight(ch[c], c ? child2_weight(im, ni) * w : w);
            break;
        case Kind::Additive:
        case Kind::ScaleRate:
            if (im->node_relevant[i]) {
                for (int ci : ch)
                    if (ci >= 0) im->give_weight(ci, w);
            }
            break;
        case Kind::AimOffset:
            tick_aim(im, ni, dt);
            if (im->node_relevant[i] && !ch.empty() && ch[0] >= 0) im->give_weight(ch[0], w);
            break;
        case Kind::Synch:
            me_tick_synch_node(im, i, dt, w);
            break;
        case Kind::Sequence:
        case Kind::Directional:
            if (im->has_sequence[i]) me_tick_sequence(im, ni, dt, w);
            break;
        default:
            if (im->node_relevant[i]) {
                for (size_t c = 0; c < ch.size(); ++c)
                    if (ch[c] >= 0) im->give_weight(ch[c], (c == 0 ? 1.f : 0.f) * w);
            }
            break;
        }
    }

    me_tick_anim_groups(im, dt);
    im->notes_done = true;
}

float bone_length(Vec3 v) {
    return detmath::sqrt(v.x*v.x + v.y*v.y + v.z*v.z);
}

// Interpolation and positive blends cannot exceed the longest input on
// any bone. Masks can select different clips on different bones, so add
// every positive excursion, even for clips with a small blend weight.
float clip_stretch(const SeqBinding& binding, const SkelMesh& mesh, bool discard_root) {
    if (binding.stretch < 0.f) {
        binding.stretch = 0.f;
        for (size_t i = 0; i < binding.tracks_of_bone.size(); ++i) {
            const float ref = bone_length(mesh.bones[i].ref.pos);
            float longest = ref;
            for (int track : binding.tracks_of_bone[i])
                for (Vec3 key : binding.seq.tracks[size_t(track)].pos) {
                    const float distance = bone_length(key);
                    if (!std::isfinite(distance)) return binding.stretch = INFINITY;
                    longest = std::max(longest, distance);
                }
            // Axis locks can combine the first and current translations.
            if (i == size_t(mesh.root_motion_bone)) binding.root_reach = 2.f*longest - ref;
            else binding.stretch += longest - ref;
        }
    }
    return binding.stretch + (discard_root ? 0.f : binding.root_reach);
}

float weapon_stretch(const std::shared_ptr<const PoseOffset>& offset) { return offset ? offset->stretch : 0.f; }

// The clip a sequence node plays, null when it adds nothing to a pose.
SeqBinding* clip_of(AnimTreeRuntime::Impl* im, int ni) {
    Object* seq_object = sequence_for_node(im, ni);
    if (!seq_object || !im->has_sequence[size_t(ni)]) return nullptr;
    SeqBinding* entry = nullptr;
    if (!ensure_node_sequence(im, ni, seq_object, &entry)) return nullptr;
    return entry->tracks_of_bone.empty() ? nullptr : entry;  // empty: from an unloaded AnimSet
}

// UAnimNodeSequence::GetBoneAtoms (0x00d05080): with weight but without a clip, the node gives the reference pose
// (0x00cedcb0). A clip that ours cannot read is another thing, and still adds nothing.
bool rests(AnimTreeRuntime::Impl* im, int ni) {
    return im->is_me() && im->has_sequence[size_t(ni)] && !sequence_for_node(im, ni);
}

// 0121BBF0: what a profile changes is the difference between two poses, the one
// of the clips made for all the weapons and the one of this weapon.
std::shared_ptr<const PoseOffset> build_weapon_pose(AnimTreeRuntime::Impl* im, const apt::Value& profile) {
    const auto& mesh = im->mesh_entry->mesh;
    const Name clip = profile.field("AnimationPoseName").as<Name>(PropKind::Name);
    const auto pose_of = [&](const char* set_field, ClipPose& pose) {
        Object* set = profile.field(set_field).object();
        ScriptArray* clips = set ? get_array(set, "Sequences") : nullptr;
        for (int32_t i = 0; clips && clips->data && i < clips->num; ++i) {
            Object* seq = array_object(clips, i);
            if (!seq || get_name(seq, "SequenceName") != clip) continue;
            SeqBinding* entry = nullptr;
            if (!ensure_sequence(*im->anim_cache, seq, set, im->mesh_entry, &entry, im->world) ||
                entry->tracks_of_bone.empty()) return false;
            pose.clip = entry;
            pose.mesh = pose.reference = &mesh;
            pose.length = entry->seq.length;
            return true;
        }
        return false;
    };
    ClipPose common, weapon;
    if (!pose_of("AnimationSet", common) || !pose_of("WeaponAnimationSet", weapon)) return nullptr;
    std::vector<uint8_t> listed(mesh.bones.size());
    const auto list = [&](const char* field) {
        const auto bones = profile.field(field);
        for (int i = 0; i < bones.array().num; ++i) {
            const auto found = im->mesh_entry->bone_by_name.find(names().str(bones.element(i).as<Name>(PropKind::Name)));
            if (found != im->mesh_entry->bone_by_name.end()) listed[size_t(found->second)] = 1;
        }
    };
    list("BoneNames");
    if (profile.field("Recursive").flag())
        for (size_t b = 1; b < mesh.bones.size(); ++b)
            if (mesh.bones[b].parent >= 0 && listed[size_t(mesh.bones[b].parent)]) listed[b] = 1;
    list("AdditionalBoneNames");
    auto offset = std::make_shared<PoseOffset>();
    offset->row.assign(mesh.bones.size(), -1);
    auto from = common.sampler(), to = weapon.sampler();
    for (size_t b = 0; b < mesh.bones.size(); ++b) {
        if (!listed[b]) continue;
        const BoneXform x = common.clip_bone(b, from, nullptr), y = weapon.clip_bone(b, to, nullptr);
        const PoseOffset::Row row{quat_normalize(quat_mul({-x.rot.x, -x.rot.y, -x.rot.z, x.rot.w}, y.rot)),
                                  {y.pos.x - x.pos.x, y.pos.y - x.pos.y, y.pos.z - x.pos.z}};
        offset->stretch += bone_length(row.move);
        offset->row[b] = int16_t(offset->rows.size());
        offset->rows.push_back(row);
    }
    return offset->rows.empty() ? nullptr : offset;
}

// The profile that holds for this clip now, null for none.
std::shared_ptr<const PoseOffset> weapon_pose_of(AnimTreeRuntime::Impl* im, int ni, const SeqBinding& entry) {
    auto& pose = im->weapon_pose;
    if (!pose.node || !entry.every_weapon || read_bool(pose.node, pose.disabled)) return nullptr;
    if (read_bool(im->nodes[size_t(ni)], im->node_props[size_t(ni)].no_weapon_pose)) return nullptr;
    const int index = read_int(pose.node, pose.index);
    if (index < 0 || size_t(index) >= pose.profiles.size()) return nullptr;
    if (!pose.built[size_t(index)]) {
        pose.built[size_t(index)] = 1;
        pose.profiles[size_t(index)] =
            build_weapon_pose(im, apt::property(pose.node, "WeaponPoseProfiles").element(index));
    }
    return pose.profiles[size_t(index)];
}

struct ClipInputs {
    ClipPose pose;
    const float (*legs)[4] = nullptr;  // in the live node
    float prev_time = 0.f, applied_rate = 1.f;
    bool turn = false;
    bool less_first = false;  // bIgnoreRootOffset
    bool moves() const {
        return (pose.options[0] == 2 || pose.options[1] == 2 || pose.options[2] == 2 || turn) && prev_time != pose.time;
    }
};

ClipInputs clip_inputs(AnimTreeRuntime::Impl* im, int ni, const SeqBinding& entry) {
    Object* node = im->nodes[size_t(ni)];
    const auto& st = im->seq_states[size_t(ni)];
    ClipInputs in;
    auto& pose = in.pose;
    pose.clip = &entry;
    pose.mesh = &im->mesh_entry->mesh;
    pose.reference = &im->reference_mesh();
    pose.time = st.time;
    pose.length = st.length;
    pose.looping = st.looping;
    pose.mesh_to_comp = im->mesh_to_comp;
    pose.comp_to_mesh = im->comp_to_mesh;
    pose.offset = weapon_pose_of(im, ni, entry);
    if (im->eye_joint >= 0 && read_bool(node, im->node_props[size_t(ni)].camera_delta))
        pose.copy_from = im->eye_joint, pose.copy_to = im->camera_joint;
    in.prev_time = st.prev_time;
    in.applied_rate = st.applied_rate;
    in.less_first = read_bool(node, im->node_props[size_t(ni)].ignore_root_offset);
    if (const Property* p = im->node_props[size_t(ni)].root_bone_option; p && node->props)
        std::memcpy(pose.options, node->props + p->offset, 3);
    // 0x00d03200, 0x00d03f27: the options of the rotation. The scripts set the
    // three axes alike, so they are read as one.
    if (const Property* p = im->node_props[size_t(ni)].root_rotation_option;
        (im->td_bot || im->td_player) && p && node->props) {
        const uint8_t* turn = node->props + p->offset;
        in.turn = turn[0] == 2 || turn[1] == 2 || turn[2] == 2;
        pose.still = (im->td_bot || im->new_poses) && turn[0] && turn[1] && turn[2];  // discarded or given away
    }
    pose.still |= in.turn;
    const auto& root = im->node_props[size_t(ni)].root;
    pose.rules = {read_bool(node, root.from_first), read_bool(node, root.no_turn), read_bool(node, root.no_place)};
    if (const auto* p = im->node_props[size_t(ni)].leg_space; p && get_bool(node, "bUseLegRotationHack2"))
        in.legs = reinterpret_cast<const float (*)[4]>(node->props + p->offset);
    return in;
}

// The movement of a clip since the last tick, in the space of the mesh, and
// its turn about the vertical of the component.
struct ClipMotion {
    Vec3 delta;
    int yaw = 0;
};
ClipMotion clip_root_motion(AnimTreeRuntime::Impl* im, const ClipInputs& in) {
    const auto& pose = in.pose;
    const auto current_root = pose.root_at(pose.time), previous_root = pose.root_at(in.prev_time);
    const Vec3 end = current_root.pos, start = previous_root.pos;
    Vec3 delta{end.x - start.x, end.y - start.y, end.z - start.z};
    if (pose.looping && in.applied_rate >= 0.0f && in.prev_time > pose.time) {
        const Vec3 last = pose.root_at(pose.length).pos, first = pose.root_at(0.0f).pos;
        delta = Vec3{last.x - start.x + end.x - first.x, last.y - start.y + end.y - first.y,
                     last.z - start.z + end.z - first.z};
    }
    // 0x00d052d0 takes the place of the first frame off the pose, and 0x00d03200 compares that pose with the last place as
    // it is in the clip: the first place comes off at each tick. The slot of a death has the setting, and `die` starts at .37.
    if (in.less_first) {
        const Vec3 first = pose.root_at(0.0f).pos;
        delta = Vec3{delta.x - first.x, delta.y - first.y, delta.z - first.z};
    }
    Vec3 comp = quat_rotate(pose.mesh_to_comp, delta);
    if (pose.options[0] != 2) comp.x = 0.0f;
    if (pose.options[1] != 2) comp.y = 0.0f;
    if (pose.options[2] != 2) comp.z = 0.0f;
    // TdMove_AnimationPlayback.StartAnimation +10/+36/+62 requests
    // translation and rotation independently. The AT_Cop canned
    // branch discards the root pose after extracting its movement.
    // Keep the delta in the clip's starting frame while the pawn turns.
    int turned = 0;
    if (in.turn) {
        auto yaw = [&](Quat q) {
            return rot_from_quat(quat_mul(quat_mul(pose.mesh_to_comp, q), pose.comp_to_mesh)).yaw;
        };
        const int previous = yaw(previous_root.rot);
        turned = int16_t(yaw(current_root.rot) - previous);
        comp = quat_rotate(quat_from_rot({0, yaw(pose.root_at(0.f).rot) - previous, 0}), comp);
    }
    return {quat_rotate(pose.comp_to_mesh, comp), turned};
}

// While these selectors take one child whole, that child is the pose.
int forwarded_child(const AnimTreeRuntime::Impl* im, int child, int& level) {
    // The player masks often compare the base pose to a slot or
    // selector forwarding that very same pose. Share the existing
    // per-frame cache entry only for an exact, unblended path.
    while (im->td_player && child >= 0 && level < 64) {
        const auto i = size_t(child);
        if (!im->has_blend[i] || (im->kinds[i] != Kind::Slot && im->kinds[i] != Kind::BlendList)) break;
        const auto& blend = im->blends[i];
        if (blend.weight_of(blend.target) != 1.f ||
            std::count(blend.weight.begin(), blend.weight.end(), 0.f) != blend.child_count - 1) break;
        child = im->child_indices[i][size_t(blend.target)];
        ++level;
    }
    return child;
}

float child2_weight(const AnimTreeRuntime::Impl* im, int ni) {
    return std::max(0.0f, std::min(1.0f,
        read_float(im->nodes[size_t(ni)], im->node_props[size_t(ni)].child2_weight, 0.0f)));
}

// UAnimNodeBlendPerBone::GetBoneAtoms (0x00cf8d40, the root at 0x00cf9b00): the movement of the clips follows the share
// that the second child has of the root bone. When only one child has a movement, it goes on whole.
float root_mask(const AnimTreeRuntime::Impl* im, int ni, float child2) {
    const auto& per_bone = im->masks[size_t(ni)]->weight;
    const auto root = size_t(im->mesh_entry->mesh.root_motion_bone);
    return child2 * (root < per_bone.size() ? per_bone[root] : 1.f);
}
// The second child is not asked at all when the first one has the whole weight of the node (0x00cf8db7).
std::pair<float, float> root_shares(const AnimTreeRuntime::Impl* im, int ni, float child2, float has_a, float has_b) {
    if (1.f - child2 >= .99999f) has_b = 0.f;
    const float second = root_mask(im, ni, child2);
    if (has_b <= 0.f || (has_a > 0.f && second <= 1e-5f)) return {has_a > 0.f ? 1.f : 0.f, 0.f};
    if (has_a <= 0.f || second >= .99999f) return {0.f, 1.f};
    return {1.f - second, second};
}

// The same sum over the bones of the limbs alone.
float limb_stretch(const SeqBinding& binding, const SkelMesh& mesh, const AnimTreeRuntime::Bodies& bodies) {
    if (binding.limb_bodies != bodies.id) {
        float sum = 0.f;
        for (size_t i = 0; i < std::min(bodies.limb.size(), binding.tracks_of_bone.size()); ++i) {
            if (!bodies.limb[i]) continue;
            const float ref = bone_length(mesh.bones[i].ref.pos);
            float longest = ref;
            for (int track : binding.tracks_of_bone[i])
                for (Vec3 key : binding.seq.tracks[size_t(track)].pos) {
                    const float distance = bone_length(key);
                    longest = std::isfinite(distance) ? std::max(longest, distance) : INFINITY;
                }
            sum += longest - ref;
        }
        binding.limb_stretch = sum;
        binding.limb_bodies = bodies.id;
    }
    return binding.limb_stretch;
}

// A reach query follows the same active edges and resolves the same
// sequence bindings. It needs neither interpolated rotations nor poses.
void eval_pose(AnimTreeRuntime::Impl* im, PoseScratch& scratch, int ni, float weight,
               PoseAcc* acc, int depth, PoseReach* reach = nullptr) {
    const float faint = im->is_me() ? kFaintChild * kFaintChild : kEpsilon;
    if (ni < 0 || weight <= faint || depth > 64) return;
    Object* node = im->nodes[size_t(ni)];
    Kind k = im->kinds[size_t(ni)];
    const auto& ch = im->child_indices[size_t(ni)];
    if (k == Kind::Sequence || k == Kind::Directional) {
        SeqBinding* entry = clip_of(im, ni);
        if (!entry) {
            if (!reach && rests(im, ni))
                for (size_t b = 0; b < im->mesh_entry->mesh.bones.size(); ++b)
                    acc->add_bone(b, im->reference(b).pos, im->reference(b).rot, weight);
            return;
        }
        if (reach) {
            reach->distance += clip_stretch(*entry, im->mesh_entry->mesh, reach->discard_root) +
                               weapon_stretch(weapon_pose_of(im, ni, *entry));
            return;
        }
        const ClipInputs in = clip_inputs(im, ni, *entry);
        auto sampler = in.pose.sampler();
        for (size_t b = 0; b < in.pose.mesh->bones.size(); ++b) {
            const auto x = in.pose.bone(b, sampler, in.legs);
            acc->add_bone(b, x.pos, x.rot, weight);
        }
        if (in.moves()) {
            const auto motion = clip_root_motion(im, in);
            acc->add_root(motion.delta, float(motion.yaw), weight);
        }
        // The player DAG can reach the same clip through several masks.
        // Avoid allocating its per-node diagnostic maps in live gameplay.
        if ((!im->td_player && !im->td_bot) || frame_observer()) acc->leaf(node) += weight;
        return;
    }
    if (ch.empty()) return;
    switch (k) {
    case Kind::Crossfade:
    case Kind::Tree:
    case Kind::BlendList:
    case Kind::Random:
    case Kind::Blend:
    case Kind::Slot: {
        if (!im->has_blend[size_t(ni)]) {
            if (ch[0] < 0) return;
            eval_pose(im, scratch, ch[0], weight, acc, depth + 1, reach);
            return;
        }
        const AnimBlendState& blend = im->blends[size_t(ni)];
        if (im->is_me()) {
            const auto share = blend_share(blend, ch.size());
            if (share.whole >= 0) return eval_pose(im, scratch, ch[size_t(share.whole)], weight, acc, depth + 1, reach);
            // Inside another blend, two children make a pose first. Its turns are units again before they count.
            const bool apart = !reach && share.counted > 1 && weight != 1.f;
            PoseAcc* into = apart ? &scratch.acquire(im->mesh_entry->mesh.bones.size()) : acc;
            for (size_t i = 0; i < ch.size(); ++i)
                if (const float part = blend.weight_of(int(i)); part > kFaintChild)
                    eval_pose(im, scratch, ch[i], apart ? part : weight * part, into, depth + 1, reach);
            if (apart) add_pose(im, *into, weight, acc);
            break;
        }
        for (size_t i = 0; i < ch.size(); ++i) {
            const float child_weight = weight * blend.weight_of(int(i));
            if (ch[i] < 0 || child_weight <= kEpsilon) continue;
            eval_pose(im, scratch, ch[i], child_weight, acc, depth + 1, reach);
        }
        break;
    }
    case Kind::PerBone: {
        if (ch.size() < 2) {
            if (ch[0] < 0) return;
            eval_pose(im, scratch, ch[0], weight, acc, depth + 1, reach);
            return;
        }
        const SkelMesh& mesh = im->mesh_entry->mesh;
        const bool pc = im->world->linker().profile() == GameProfile::MirrorsEdge;
        if (reach) {
            for (int child : {ch[0], ch[1]})
                eval_pose(im, scratch, child, 1.f, nullptr, depth + 1, reach);
            return;
        }
        auto input = [&](int child) -> const PoseAcc& {
            int level = depth + 1;
            child = forwarded_child(im, child, level);
            // Only share unit-weight PC inputs. Alice evaluates both
            // branches independently, even if they name the same child.
            int* cached = pc && child >= 0 ? &scratch.masks[size_t(child)] : nullptr;
            if (cached && *cached >= 0) return *scratch.poses[size_t(*cached)];
            if (cached && *cached == PoseScratch::evaluating)
                throw VmError{"cycle in PC per-bone mask graph"};
            if (cached) *cached = PoseScratch::evaluating;
            const size_t index = scratch.used;
            auto& pose = scratch.acquire(mesh.bones.size());
            eval_pose(im, scratch, child, 1.0f, &pose, level);
            if (cached) *cached = int(index);
            return pose;
        };
        const auto& a = input(ch[0]);
        const auto& b = input(ch[1]);
        const float child2 = child2_weight(im, ni);
        const auto& per_bone = im->masks[size_t(ni)]->weight;
        if (pc && mesh.bones.size() <= BoneSet::limit) {
            mask_pose(a, b, im->reference_mesh(), *im->masks[size_t(ni)], child2, BoneSet::first(mesh.bones.size()),
                      weight, *acc);
        } else {
            for (size_t bone = 0; bone < mesh.bones.size(); ++bone) {
                const auto x = mask_bone(a, b, bone, im->reference(bone), child2, per_bone, pc);
                acc->add_bone(bone, x.pos, x.rot, weight);
            }
        }
        float trace_mix = child2;
        if (im->td_player && frame_observer() && !per_bone.empty() && !mesh.bones.empty()) {
            // A full-weight CameraJoint or head mask covers only that branch.
            // Reporting it as a full-body clip hides the actual locomotion.
            float coverage = 0.f;
            for (size_t i = 0; i < mesh.bones.size(); ++i)
                coverage += i < per_bone.size() ? per_bone[i] : 1.f;
            trace_mix *= coverage / float(mesh.bones.size());
        }
        for (const auto& l : a.leaves) acc->leaf(l.first) += l.second * (1.0f - trace_mix) * weight;
        for (const auto& l : b.leaves) acc->leaf(l.first) += l.second * trace_mix * weight;
        const auto share = root_shares(im, ni, child2, a.root_weight, b.root_weight);
        for (const auto& [part, k] : {std::pair{&a, share.first}, std::pair{&b, share.second}}) {
            if (k <= 0.0f) continue;
            const float each = k / part->root_weight;
            acc->add_root({part->root_delta.x * each, part->root_delta.y * each, part->root_delta.z * each},
                          part->root_yaw * each, weight);
            acc->root_weight += weight * (k - 1.0f);
        }
        break;
    }
    case Kind::IgnoreTransforms: {
        if (reach) {
            eval_pose(im, scratch, ch[0], weight, nullptr, depth + 1, reach);
            return;
        }
        // TdAnimNodeIgnoreTransforms::GetBoneAtoms (0x012109d0). Keep
        // motion extraction and every other local track from the child.
        // Replace only this branch's contribution, even inside a blend.
        for (auto& saved : im->ignored) {
            if (saved.node != ni) continue;
            saved.pos = acc->pos[saved.bone];
            saved.rot = acc->rot[saved.bone];
            saved.weight = acc->weight[saved.bone];
        }
        eval_pose(im, scratch, ch[0], weight, acc, depth + 1, reach);
        for (const auto& saved : im->ignored) {
            if (saved.node != ni) continue;
            const auto b = saved.bone;
            acc->pos[b] = saved.pos;
            acc->rot[b] = saved.rot;
            acc->weight[b] = saved.weight;
            const auto& ref = im->reference(b);
            acc->add_bone(b, ref.pos, ref.rot, weight);
        }
        break;
    }
    case Kind::Additive: {
        eval_pose(im, scratch, ch[0], weight, acc, depth + 1, reach);
        if (ch.size() > 1) {
            eval_pose(im, scratch, ch[1], weight * child2_weight(im, ni), acc, depth + 1, reach);
        }
        break;
    }
    case Kind::AimOffset:
        if (ch[0] >= 0 && !reach) {
            eval_aim(im, scratch, ni, ch[0], weight, acc, depth + 1);
            break;
        }
        if (reach) reach->distance += aim_stretch(im, ni);
        [[fallthrough]];
    case Kind::ScaleRate:
    case Kind::Synch:
    case Kind::Other:
        if (ch[0] >= 0) eval_pose(im, scratch, ch[0], weight, acc, depth + 1, reach);
        break;
    default:
        break;
    }
}

// The reach question of eval_pose with one visit per node. The masks of a guard
// share their branches, so eval_pose meets the same clip many times. A bone is a
// blend of its inputs, whichever way they come, and each clip and each aim need
// to count once. Weights are only compared with zero, because a branch that is
// faint on one path may be strong on another.
void reach_once(AnimTreeRuntime::Impl* im, int root, PoseReach& reach) {
    constexpr size_t most = 1024;
    if (reach_walk_slow || im->nodes.size() > most) {
        eval_pose(im, im->pose_scratch, root, 1.f, nullptr, 0, &reach);
        return;
    }
    uint32_t seen[most / 32]{};
    int16_t open[most];
    size_t count = 0;
    const auto visit = [&](int ni) {
        if (ni < 0 || (seen[ni >> 5] >> (ni & 31) & 1)) return;
        seen[ni >> 5] |= 1u << (ni & 31);
        open[count++] = int16_t(ni);
    };
    visit(root);
    while (count) {
        const int ni = open[--count];
        const auto n = size_t(ni);
        const auto& ch = im->child_indices[n];
        switch (im->kinds[n]) {
        case Kind::Sequence:
        case Kind::Directional: {
            Object* clip = sequence_for_node(im, ni);
            SeqBinding* entry = nullptr;
            if (!clip || !im->has_sequence[n] || !ensure_node_sequence(im, ni, clip, &entry) ||
                entry->tracks_of_bone.empty()) break;
            const auto& mesh = im->mesh_entry->mesh;
            reach.distance += clip_stretch(*entry, mesh, reach.discard_root) +
                              weapon_stretch(weapon_pose_of(im, ni, *entry));
            break;
        }
        case Kind::Crossfade:
        case Kind::Tree:
        case Kind::BlendList:
        case Kind::Random:
        case Kind::Blend:
        case Kind::Slot:
            if (ch.empty()) break;
            if (!im->has_blend[n]) visit(ch[0]);
            else
                for (size_t i = 0; i < ch.size(); ++i)
                    if (im->blends[n].weight_of(int(i)) != 0.f) visit(ch[i]);
            break;
        case Kind::PerBone:
        case Kind::Additive:
            for (size_t i = 0; i < std::min<size_t>(ch.size(), 2); ++i) visit(ch[i]);
            break;
        case Kind::AimOffset:
            if (ch.empty()) break;
            reach.distance += aim_stretch(im, ni);
            visit(ch[0]);
            break;
        case Kind::IgnoreTransforms:
        case Kind::ScaleRate:
        case Kind::Synch:
        case Kind::Other:
            if (!ch.empty()) visit(ch[0]);
            break;
        default:
            break;
        }
    }
}

SwingPose swing_of(AnimTreeRuntime::Impl* im) {
    SwingPose out;
    if (!im->swing) return out;
    out.strength = read_float(im->swing, im->swing_strength);
    if (out.strength > 0.f) {
        out.turn = im->swing_rotation.read(im->swing, Rot3{});
        out.shift = im->swing_translation.read(im->swing, Vec3{});
        out.component = im->component_rotation.read(im->component, Rot3{});
    }
    if (im->swing_root && im->root_translation_space.read(im->swing_root, uint8_t{}) == 4) {
        out.grip = read_float(im->swing_root, im->swing_strength);
        out.grip_shift = im->swing_translation.read(im->swing_root, Vec3{});
    }
    return out;
}

// GOG D134C0 turns the bone in its own space, with or without bAddRotation. The sine table of the PC has 16384
// steps, so the two low bits of an angle are lost.
void bone_turns(AnimTreeRuntime::Impl* im, std::vector<BoneTurn>& out) {
    out.clear();
    for (const auto& control : im->turn_controls) {
        const float strength = read_float(control.object, im->control_fields.strength);
        if (strength <= 1.e-5f) continue;
        const auto r = im->control_fields.rotation.read(control.object, Rot3{});
        out.push_back({control.bone, quat_from_rot({r.pitch & ~3, r.yaw & ~3, r.roll & ~3}), strength});
    }
    for (const auto& control : im->shift_controls) {
        const float strength = control.turns ? read_float(control.object, im->control_fields.strength) : 0.f;
        const auto r = control.rotation.read(control.object, Rot3{});
        if (strength <= 1.e-5f || !((r.pitch | r.yaw | r.roll) & ~3)) continue;
        out.push_back({control.bone, quat_from_rot({r.pitch & ~3, r.yaw & ~3, r.roll & ~3}), strength});
    }
}

void head_look(AnimTreeRuntime::Impl* im, HeadLook& out) {
    out.clear();
    if (!im->head_pitch || !im->head_yaw || im->head_chest < 0) return;
    const auto strength = [&](Object* control) { return read_float(control, im->control_fields.strength); };
    out.head.pitch_strength = strength(im->head_pitch), out.head.yaw_strength = strength(im->head_yaw);
    const bool turns = out.head.pitch_strength > 1.e-5f || out.head.yaw_strength > 1.e-5f;
    const bool looks = std::any_of(im->eye_controls.begin(), im->eye_controls.end(),
                                   [&](const auto& eye) { return strength(eye.object) > 1.e-5f; });
    if (!turns && !looks) return;
    const auto body = quat_mul(quat_from_rot(im->actor_rotation.read(im->owner, Rot3{})),
                               quat_from_rot(im->component_turn.read(im->component, Rot3{})));
    const auto to_world = quat_mul(body, im->mesh_to_comp);
    const auto& aim = im->head_aim;
    if (turns) {
        out.head.head = im->head_bone, out.head.chest = size_t(im->head_chest);
        out.head.to_world = to_world;
        out.head.pitch = aim.pitch, out.head.yaw = aim.yaw;
        out.head.least = aim.least, out.head.most = aim.most;
    }
    if (!looks) return;
    const auto target = to_component(im, aim.target);
    if (out.head.head && im->eye_joint > 0) {
        out.lids = aim.lids, out.target = target, out.eye_joint = size_t(im->eye_joint);
        for (const auto& lid : im->lid_controls)
            if (const float share = strength(lid.object); share > 1.e-5f)
                out.lid_moves.push_back({lid.bone, lid.lower, lid.side, share});
    }
    const auto up = quat_rotate({-to_world.x, -to_world.y, -to_world.z, to_world.w}, {0, 0, 1});
    for (const auto& eye : im->eye_controls) {
        const float share = strength(eye.object);
        if (share <= 1.e-5f) continue;
        out.eyes.push_back(eye.turn);
        out.eyes.back().target = target, out.eyes.back().up = up, out.eyes.back().strength = share;
    }
}

// GOG 012220C0, asked when the pose is made. The neck reaches forward when she looks down, and the arms go with it.
struct ArmAim {
    Rot3 turn;
    Vec3 reach{};  // in the world
};

ArmAim arm_aim(World& w, Object* pawn, const Rot3& look) {
    ArmAim out{{int16_t(look.yaw - w.get_rot(pawn, "Rotation").yaw), 0, -look.pitch}};
    if (Object* neck = w.get_object(pawn, "SwanNeck1p")) {  // 011B3A00
        const auto reach = w.get_vec(neck, "Translation");
        float ahead[3];
        rot_to_vector(0, w.get_rot(pawn, "PlayerCameraRotation").yaw, ahead);
        out.reach = {ahead[0] * reach.x, ahead[1] * reach.x, -reach.y};
    }
    return out;
}

void arm_aims(AnimTreeRuntime::Impl* im, std::vector<BoneAim>& out) {
    out.clear();
    if (im->arm_controls.empty()) return;
    auto& w = *im->world;
    Object* view = w.get_object(im->owner, "Controller");
    if (!view) return;
    const auto aim = arm_aim(w, im->owner, w.get_rot(view, "Rotation"));
    const auto turn = quat_from_rot({aim.turn.pitch & ~3, 0, aim.turn.roll & ~3});
    const auto back = [](const Rot3& r) { const auto q = quat_from_rot(r); return Quat{-q.x, -q.y, -q.z, q.w}; };
    const auto shift = quat_rotate(im->comp_to_mesh, quat_rotate(back(im->component_turn.read(im->component, Rot3{})),
                                                                 quat_rotate(back(w.get_rot(im->owner, "Rotation")), aim.reach)));
    for (const auto& control : im->arm_controls) {
        const float strength = read_float(control.object, im->control_fields.strength);
        if (strength > 1.e-5f) out.push_back({control.bone, turn, shift, strength});
    }
}

void bone_shifts(AnimTreeRuntime::Impl* im, std::vector<BoneShift>& out) {
    out.clear();
    for (const auto& control : im->shift_controls) {
        const float strength = read_float(control.object, im->control_fields.strength);
        if (strength <= 1.e-5f) continue;
        auto shift = control.translation.read(control.object, Vec3{});
        if (!shift.x && !shift.y && !shift.z) continue;
        if (!control.own_space) {  // the axes of the actor
            const auto q = quat_from_rot(im->component_turn.read(im->component, Rot3{}));
            shift = quat_rotate(im->comp_to_mesh, quat_rotate({-q.x, -q.y, -q.z, q.w}, shift));
        }
        out.push_back({control.bone, shift, control.own_space, strength});
    }
}

// The recoil of the package starts at -2.4: until the first shot the hand is that far in front of its clip.
void limb_pulls(AnimTreeRuntime::Impl* im, std::vector<LimbPull>& out) {
    out.clear();
    for (const auto& control : im->limb_controls) {
        float strength = read_float(control.object, im->control_fields.strength);
        if (control.eased) strength = strength * strength * (3.f - 2.f * strength);
        if (strength <= 1.e-5f) continue;
        out.push_back(control.pull);
        auto& pull = out.back();
        pull.strength = strength;
        pull.place = control.effector.read(control.object, Vec3{});
        pull.elbow = pull.elbow_on_arm ? control.elbow : to_component(im, control.elbow);
        switch (control.space.read(control.object, uint8_t(0))) {
        case 0: pull.place = to_component(im, pull.place), pull.from = -1; break;
        case 2: pull.from = -1; break;
        case 3: pull.from = int(pull.forearm); break;
        case 4: pull.from = int(pull.hand); break;
        case 5: break;
        default: out.pop_back(); im->world->note_once("animtree: a hand is pulled in the space of its actor");
        }
    }
}

// The world of the bones: a point p of them is at origin + axis * p.
BoneSpace bone_space(AnimTreeRuntime::Impl* im) {
    const auto& mesh = im->mesh_entry->mesh;
    const Quat basis = quat_from_rot({mesh.rot_origin[0], mesh.rot_origin[1], mesh.rot_origin[2]});
    const auto world_of = [&](Vec3 v, bool direction) {
        v = quat_rotate(basis, v);
        return animtree_component_to_world(*im->world, im->component, im->owner, &v, direction) ? v : Vec3{};
    };
    return {world_of(mesh.mesh_origin, false), {world_of({1, 0, 0}, true), world_of({0, 1, 0}, true), world_of({0, 0, 1}, true)}};
}

FootControl read_foot(Object* o) {
    FootControl c;
    c.offset = get_float(o, "FootOffset");
    c.most_up = get_float(o, "MaxUpAdjustment"), c.most_down = get_float(o, "MaxDownAdjustment");
    c.most_turn = get_float(o, "MaxFootOrientAdjust");
    c.place_speed = get_float(o, "PositionInterpolationSpeed"), c.turn_speed = get_float(o, "RotationInterpolationSpeed");
    c.bone_axis = get_byte(o, "BoneAxis"), c.up_axis = get_byte(o, "FootUpAxis");
    c.bone_flipped = get_bool(o, "bInvertBoneAxis"), c.up_flipped = get_bool(o, "bInvertFootUpAxis");
    c.aligns = get_bool(o, "bAlignFootPlacement"), c.turns = get_bool(o, "bOrientFootToGround");
    c.only_up = get_bool(o, "bOnlyEnableForUpAdjustment");
    c.eases_place = get_bool(o, "bInterpolatePosition"), c.eases_turn = get_bool(o, "bInterpolateRotation");
    c.up_turn = TickOffset<PropKind::Struct>(prop(o, "FootRotOffset")).read(o, Rot3{});
    c.fresh = get_bool(o, "bResetOnActivated");
    c.height = get_float(o, "InterpolatedPosition");
    c.rotation = TickOffset<PropKind::Struct>(prop(o, "InterpolatedRotation")).read(o, Rot3{});
    return c;
}

struct WhoStands {
    bool td_pawn = false, slope = false, settled = false;
    float dt = 0.f;
};

// One foot, from the pose without it (PC 0x01223770). Adds nothing when the leg and the foot stay as they are.
// `ask` gives what the ray meets.
template<class Ask>
void place_foot(World& w, Object* control, const SkelMesh& mesh, LimbPull pull, const BoneSpace& space, const BoneXform* local,
                const WhoStands& who, Ask ask, std::vector<LimbPull>* out) {
    const auto in_component = [&](const BoneXform* pose, size_t bone) {
        BoneXform x;
        for (int b = int(bone); b >= 0; b = b ? mesh.bones[size_t(b)].parent : -1) x = xform_mul(pose[b], x);
        return x;
    };
    auto rules = read_foot(control);
    const auto hip = in_component(local, pull.arm), foot = in_component(local, pull.hand);
    const auto ray = foot_ray(rules, space, hip, foot, who.td_pawn);
    Ground ground = ask(ray);
    const auto goal = foot_goal(rules, ray, ground, who.slope, who.settled, who.dt);
    pull.bends = rules.placed;
    pull.place = space.in(goal);
    auto moved = foot;
    if (pull.bends) {
        thread_local std::vector<BoneXform> leg;
        leg.assign(local, local + mesh.bones.size());
        pull.strength = 1.f;
        pull.apply(mesh, leg.data());
        moved = in_component(leg.data(), pull.hand);
    }
    pull.turns = foot_turn(rules, space, moved, goal, ground, who.slope, who.dt, &pull.turn);
    w.set_vec(control, "EffectorLocation", goal);
    w.set_byte(control, "EffectorLocationSpace", 0);
    w.set_bool(control, "bAdjustFootPlacement", rules.placed);
    w.set_bool(control, "bAdjustFootRotation", rules.turned);
    w.set_bool(control, "bResetOnActivated", rules.fresh);
    w.set_float(control, "InterpolatedPosition", rules.height);
    TickOffset<PropKind::Struct>(prop(control, "InterpolatedRotation")).write(control, rules.rotation);
    if (pull.bends || pull.turns) out->push_back(pull);
}

bool feet_due(AnimTreeRuntime::Impl* im) {
    return !feet_off && std::any_of(im->foot_controls.begin(), im->foot_controls.end(), [&](const auto& c) {
        return read_float(c.object, im->control_fields.strength) > 1.e-5f;
    });
}

// `pose` gives the local bones of a set, the ones above each foot.
template<class Pose>
void place_feet(AnimTreeRuntime::Impl* im, std::vector<LimbPull>& out, Pose pose) {
    out.clear();
    if (!feet_due(im)) return;
    const auto space = bone_space(im);
    auto& w = *im->world;
    WhoStands who;
    who.td_pawn = im->owner && im->owner->is_a(w.linker().find_class("TdGame.TdPawn"));
    who.slope = who.td_pawn && w.get_vec(im->owner, "Floor").z != 1.f;
    who.settled = who.td_pawn && w.get_float(im->owner, "SmoothOffset") == 0.f;
    who.dt = w.get_float(w.world_info(), "DeltaSeconds");
    static const bool trace = std::getenv("ME_FEET_TRACE") != nullptr;
    // 0x012c6a90. When the ray meets nothing the PC reads a normal that nobody has written; here the leg then stretches.
    const auto ask = [&](const FootRay& ray) {
        SweepHit met;
        Ground ground;
        ground.hit = me_trace::movement_hit(w, im->owner, ray.hip, ray.end, {}, 0x2086, met);
        ground.place = met.location, ground.normal = ground.hit ? met.normal : Vec3{0, 0, 1};
        if (trace) {
            const auto at = w.get_vec(im->owner, "Location");
            std::fprintf(stderr, "foot_ray hip %.3f %.3f %.3f foot %.3f %.3f %.3f end %.3f %.3f %.3f hit %d at %.3f %.3f %.3f floor %.4f level %d settled %d", ray.hip.x - at.x,
                         ray.hip.y - at.y, ray.hip.z - at.z, ray.foot.x - at.x, ray.foot.y - at.y, ray.foot.z - at.z, ray.end.x - at.x, ray.end.y - at.y,
                         ray.end.z - at.z, ground.hit, ground.place.x - at.x, ground.place.y - at.y, ground.place.z - at.z, ground.normal.z, !who.slope, who.settled);
        }
        return ground;
    };
    for (const auto& control : im->foot_controls) {
        float strength = read_float(control.object, im->control_fields.strength);
        if (control.eased) strength = strength * strength * (3.f - 2.f * strength);
        if (strength <= 1.e-5f) continue;
        const size_t before = out.size();
        place_foot(w, control.object, im->mesh_entry->mesh, control.pull, space, pose(control.chain), who, ask, &out);
        if (out.size() > before) out.back().strength = strength;
        if (trace) {
            const auto at = w.get_vec(im->owner, "Location"), to = w.get_vec(control.object, "EffectorLocation");
            std::fprintf(stderr, " goal %.3f %.3f %.3f moves %d strength %.3f bone %u\n", to.x - at.x, to.y - at.y, to.z - at.z, out.size() > before, strength, unsigned(control.pull.hand));
        }
    }
}

// Both attached weapon components request this. Their shared clip
// contains the full path of the hand, already applied by its socket.
// Keep the relative motion of the slide, trigger and other child bones.
bool discards_root(AnimTreeRuntime::Impl* im) {
    return im->is_me() && cached_bool(im, im->component, "bForceDiscardRootMotion");
}

const std::vector<FaceMove>* face_moves(AnimTreeRuntime::Impl* im) {
    return im->is_me() ? im->anim_cache->faces.moves(*im->world, im->component, im->mesh_entry->mesh) : nullptr;
}

// `planned_feet`: the feet of the plan are this moment's, their rays are not asked again.
void build_pose_now(AnimTreeRuntime::Impl* im, bool planned_feet = false) {
    AMR_COUNT_WORK((++n->poses[work::asking_phase()], n->bones += im->mesh_entry->mesh.bones.size()));
    perf::RootZone<perf::RootPose> zone;
    im->sampled_reach = -1.f;
    im->ball_bodies = 0;
    im->pose_pending = false;
    im->particle_bones_current = false;
    const SkelMesh& mesh = im->mesh_entry->mesh;
    // A nested pose query must not reset an outer evaluation's buffers.
    PoseScratch scratch;
    std::swap(scratch, im->pose_scratch);
    scratch.used = 0;
    if (im->is_me()) scratch.masks.assign(im->nodes.size(), PoseScratch::unused);
    auto& acc = scratch.acquire(mesh.bones.size());
    im->playback_yaw = 0;
    if (im->tree_root) eval_pose(im, scratch, im->root_index, 1.0f, &acc, 0);
    im->local_pose.resize(mesh.bones.size());
    for (size_t b = 0; b < mesh.bones.size(); ++b) im->local_pose[b] = acc.bone(b, im->reference(b));
    const bool discard = discards_root(im);
    const size_t root = size_t(mesh.root_motion_bone);
    if (discard && root < im->local_pose.size()) im->local_pose[root] = im->reference(root);
    if (im->swing && !im->local_pose.empty()) swing_of(im).apply(im->local_pose.front(), im->comp_to_mesh);
    const auto* face = face_moves(im);
    im->plan.face.clear();
    if (face) im->plan.face = *face;
    bone_shifts(im, im->plan.shifts);
    limb_pulls(im, im->plan.limbs);
    bone_turns(im, im->plan.turns);
    arm_aims(im, im->plan.arms);
    head_look(im, im->plan.look);
    apply_controls(im->plan.face, im->plan.shifts, im->plan.limbs, im->plan.turns, im->plan.arms, im->plan.look, mesh, nullptr, im->local_pose.data());
    if (!planned_feet) place_feet(im, im->plan.feet, [&](const BoneSet&) { return im->local_pose.data(); });
    for (const auto& foot : im->plan.feet) foot.apply(mesh, im->local_pose.data());
    im->has_root_motion = !discard && acc.root_weight > 0.0f;
    im->root_motion = im->has_root_motion
        ? Vec3{acc.root_delta.x / acc.root_weight, acc.root_delta.y / acc.root_weight, acc.root_delta.z / acc.root_weight}
        : Vec3{0, 0, 0};
    if (im->has_root_motion) im->playback_yaw = ue_round(acc.root_yaw / acc.root_weight);
    // Normalise the leaf weights for the trace.
    im->leaves.clear();
    float total = 0.0f;
    for (const auto& kv : acc.leaves) total += kv.second;
    for (const auto& kv : acc.leaves) {
        if (!kv.first || kv.second <= 1e-6f) continue;
        AnimLeaf leaf;
        const int si = node_index(im, kv.first);
        const Name name = si >= 0 ? read_name(kv.first, im->node_props[size_t(si)].anim_seq_name) :
            get_name(kv.first, "AnimSeqName");
        leaf.sequence = names().str(name);
        leaf.weight = total > 0.0f ? kv.second / total : 0.0f;
        if (si >= 0 && im->has_sequence[size_t(si)]) {
            const auto& st = im->seq_states[size_t(si)];
            leaf.time = st.time;
            leaf.length = st.length;
            leaf.looping = st.looping;
            leaf.rate = st.applied_rate;
            leaf.clip_speed = st.clip_speed;
            leaf.foot_speed = leaf.clip_speed * leaf.rate;
            leaf.speed_scaled = st.speed_scaled;
        }
        im->leaves.push_back(std::move(leaf));
    }
    // No trace entry in scratch should retain a node past this build.
    for (size_t i = 0; i < scratch.used; ++i) scratch.poses[i]->leaves.clear();
    std::swap(scratch, im->pose_scratch);
    std::sort(im->leaves.begin(), im->leaves.end(),
              [](const AnimLeaf& a, const AnimLeaf& b) { return a.weight > b.weight; });
    im->skinned_valid = false;
}

void update_owner_state(AnimTreeRuntime::Impl* im) {
    im->speed = 0.0f;
    im->movement = 0;
    im->global_rate = cached_float(im, im->component, "GlobalAnimRateScale", 1.0f);
    if (im->global_rate <= 0.0f) im->global_rate = 1.0f;
    Object* owner = im->owner;
    if (!owner) return;
    const Vec3 v = cached_vec(im, owner, "Velocity");
    im->speed = detmath::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    im->ground_speed = detmath::sqrt(v.x * v.x + v.y * v.y);
    if (im->td_player || im->td_bot) {
        im->movement = cached_byte(im, owner, "AnimationMovementState");
        if (!im->movement) im->movement = cached_byte(im, owner, "MovementState");
        if (im->ground_speed > 1.e-4f) {
            const int yaw = im->world->get_rot(owner, "Rotation").yaw;
            const float c = UeMath::get().cos_u(yaw), s = UeMath::get().sin_u(yaw);
            auto& d = im->td_direction;
            d.right = c*v.y - s*v.x;
            d.ahead = c*v.x + s*v.y;
        }
        // The flag of the pawn at any speed, as TdAnimNodeDirSwitch asks for it (PC 0x01212e00).
        // TickSpecial owns hysteresis and speed sampling.
        im->td_direction.forward = read_bool(owner, im->owner_forward, im->td_direction.forward);
        return;
    }
    int m = int(cached_byte(im, owner, "BasicMovementState", 0));
    // The player movement states write BasicMovementState, but the entry
    // transitions of the orphanage run never reach SetPlayerBasicMovementState
    // before the velocity changes. The native node then falls back to the
    // requested walking/running cap and flags; bIsSprinting is the fourth child.
    if (m == 0 && im->speed > 20.0f)
        m = cached_bool(im, owner, "bIsSprinting") ? 3 : (requests_walk(im, owner) ? 1 : 2);
    else if (m >= 1 && m <= 3 && im->speed < 5.0f)
        m = 0;
    im->movement = m;
}

bool skin_pose(AnimTreeRuntime::Impl* im, std::vector<SkelVertex>* out, Vec3* bmin, Vec3* bmax,
               bool in_place = false) {
    ensure_geometry(*im->anim_cache, *im->mesh_entry);
    const SkelMesh& mesh = im->mesh_entry->mesh;
    std::vector<BoneXform> world(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        const BoneXform& l = im->local_pose[i];
        const int parent = mesh.bones[i].parent;
        BoneXform local = l;
        // The Vita renderer draws the body in place: the baked Bip01 forward
        // travel is replaced by pawn physics. Suppress the same translation
        // here so a host preview strip shows the feet the console shows.
        if (in_place && same_name(mesh.bones[i].name, "Bip01")) local.pos.y = mesh.bones[i].ref.pos.y;
        if (parent >= 0 && size_t(parent) < i)
            world[i] = xform_mul(world[size_t(parent)], local);
        else
            world[i] = local;
    }
    std::vector<BoneXform> bind;
    skel_bind_world(mesh, &bind);
    std::vector<Mat4> skin;
    skin.reserve(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i)
        skin.push_back(mat4_mul(mat4_from_xform(world[i]), mat4_rigid_inverse(mat4_from_xform(bind[i]))));
    out->resize(mesh.vertices.size());
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        SkelVertex& v = (*out)[i];
        skin_vertex(mesh.vertices[i], skin, &v.pos, &v.normal);
        v.u = mesh.vertices[i].u;
        v.v = mesh.vertices[i].v;
        lo.x = std::min(lo.x, v.pos.x); lo.y = std::min(lo.y, v.pos.y); lo.z = std::min(lo.z, v.pos.z);
        hi.x = std::max(hi.x, v.pos.x); hi.y = std::max(hi.y, v.pos.y); hi.z = std::max(hi.z, v.pos.z);
    }
    if (bmin) *bmin = lo;
    if (bmax) *bmax = hi;
    return true;
}

bool compose_component_bones(const AnimTreeRuntime::Impl* im, std::vector<BoneXform>* out, bool in_place = false) {
    const SkelMesh& mesh = im->mesh_entry->mesh;
    if (im->local_pose.size() != mesh.bones.size()) return false;
    out->assign(mesh.bones.size(), BoneXform{});
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        const int parent = mesh.bones[i].parent;
        BoneXform local = im->local_pose[i];
        // Ordinary locomotion is already supplied by pawn physics. The cooked
        // run carries forward travel in Bip01.Y and wraps it every cycle.
        // Match the .van renderer's in-place policy; preserve sway and bob.
        if (in_place && same_name(mesh.bones[i].name, "Bip01")) local.pos.y = mesh.bones[i].ref.pos.y;
        if (parent >= 0 && size_t(parent) < i)
            (*out)[i] = xform_mul((*out)[size_t(parent)], local);
        else
            (*out)[i] = local;
    }
    return true;
}

// Writes the operations behind one accumulator, in the order of eval_pose and
// with its weights. `root` also sums the movement of the clips.
struct PlanWriter {
    AnimTreeRuntime::Impl* im;
    bool root;
    PosePlan& plan;
    decltype(AnimCache::planning)& memory;

    int acquire() {
        memory.sums.push_back({});
        return plan.poses++;
    }
    PosePlan::Step& step(PosePlan::Do what, int into, float weight) {
        plan.steps.push_back({what, int16_t(into)});
        plan.steps.back().weight = weight;
        return plan.steps.back();
    }
    void add_root(int into, int from, float k) {
        auto &to = memory.sums[size_t(into)], &part = memory.sums[size_t(from)];
        if (part.weight <= 0.0f || k <= 0.0f) return;
        to.delta.x += part.delta.x * k;
        to.delta.y += part.delta.y * k;
        to.delta.z += part.delta.z * k;
        to.yaw += part.yaw * k;
        to.weight += part.weight * k;
    }
    // A finished pose gives its movement whole, however few of its clips have one.
    void pass_root(int into, int from, float weight) {
        if (const float part = memory.sums[size_t(from)].weight; part > 0.f) add_root(into, from, weight / part);
    }

    int input(int child, int depth) {
        child = forwarded_child(im, child, depth);
        int* cached = child >= 0 ? &memory.masks[size_t(child)] : nullptr;
        if (cached && *cached >= 0) return *cached;
        if (cached && *cached == PoseScratch::evaluating) throw VmError{"cycle in PC per-bone mask graph"};
        if (cached) *cached = PoseScratch::evaluating;
        const int pose = acquire();
        visit(child, 1.f, pose, depth);
        if (cached) *cached = pose;
        return pose;
    }

    void visit(int ni, float weight, int into, int depth) {
        if (ni < 0 || weight <= kFaintChild * kFaintChild || depth > 64) return;
        const Kind k = im->kinds[size_t(ni)];
        const auto& ch = im->child_indices[size_t(ni)];
        if (k == Kind::Sequence || k == Kind::Directional) {
            const auto* entry = clip_of(im, ni);
            if (!entry) {
                if (rests(im, ni)) step(PosePlan::Do::Rest, into, weight);
                return;
            }
            const auto in = clip_inputs(im, ni, *entry);
            auto& leaf = step(PosePlan::Do::Clip, into, weight);
            leaf.index = int16_t(plan.clips.size());
            plan.clips.push_back(in.pose);
            if (in.legs) {
                leaf.link = int16_t(plan.legs.size());
                plan.legs.emplace_back();
                std::memcpy(plan.legs.back().data(), in.legs, sizeof plan.legs.back());
            }
            if (root && in.moves()) {
                const auto [delta, yaw] = clip_root_motion(im, in);
                auto& sum = memory.sums[size_t(into)];
                sum.delta.x += delta.x * weight;
                sum.delta.y += delta.y * weight;
                sum.delta.z += delta.z * weight;
                sum.yaw += float(yaw) * weight;
                sum.weight += weight;
            }
            return;
        }
        if (ch.empty()) return;
        switch (k) {
        case Kind::Crossfade:
        case Kind::Tree:
        case Kind::BlendList:
        case Kind::Random:
        case Kind::Blend:
        case Kind::Slot: {
            if (!im->has_blend[size_t(ni)]) return visit(ch[0], weight, into, depth + 1);
            const auto& blend = im->blends[size_t(ni)];
            const auto share = blend_share(blend, ch.size());
            if (share.whole >= 0) return visit(ch[size_t(share.whole)], weight, into, depth + 1);
            // Inside another blend, two children make a pose first. Its turns are units again before they count.
            const bool apart = share.counted > 1 && weight != 1.f;
            const int pose = apart ? acquire() : into;
            for (size_t i = 0; i < ch.size(); ++i)
                if (const float part = blend.weight_of(int(i)); part > kFaintChild)
                    visit(ch[i], apart ? part : weight * part, pose, depth + 1);
            if (!apart) break;
            step(PosePlan::Do::Blend, into, weight).a = int16_t(pose);
            pass_root(into, pose, weight);
            break;
        }
        case Kind::PerBone: {
            if (ch.size() < 2) return visit(ch[0], weight, into, depth + 1);
            const int a = input(ch[0], depth + 1), b = input(ch[1], depth + 1);
            const float child2 = child2_weight(im, ni);
            auto& mask = step(PosePlan::Do::Mask, into, weight);
            mask.a = int16_t(a);
            mask.b = int16_t(b);
            mask.child2 = child2;
            mask.mask = im->masks[size_t(ni)].get();
            const float has_a = memory.sums[size_t(a)].weight, has_b = memory.sums[size_t(b)].weight;
            const auto share = root_shares(im, ni, child2, has_a, has_b);
            if (share.first > 0.0f) add_root(into, a, share.first / has_a * weight);
            if (share.second > 0.0f) add_root(into, b, share.second / has_b * weight);
            break;
        }
        case Kind::IgnoreTransforms: {
            const size_t first = plan.steps.size();
            for (const auto& bone : im->ignored)
                if (bone.node == ni) step(PosePlan::Do::Hide, into, 0.f).index = int16_t(bone.bone);
            const size_t end = plan.steps.size();
            visit(ch[0], weight, into, depth + 1);
            for (size_t s = first; s < end; ++s) {
                plan.steps[s].link = int16_t(plan.steps.size());
                const auto bone = plan.steps[s].index;
                step(PosePlan::Do::Bind, into, weight).index = bone;
            }
            break;
        }
        case Kind::Additive:
            visit(ch[0], weight, into, depth + 1);
            if (ch.size() > 1) visit(ch[1], weight * child2_weight(im, ni), into, depth + 1);
            break;
        case Kind::AimOffset: {
            if (ch[0] < 0) break;
            AimPose aim;
            if (!aim_of(im, ni, aim)) {
                visit(ch[0], weight, into, depth + 1);
                break;
            }
            const int from = acquire();
            visit(ch[0], 1.f, from, depth + 1);
            auto& point = step(PosePlan::Do::Aim, into, weight);
            point.a = int16_t(from);
            point.index = int16_t(plan.aims.size());
            plan.aims.push_back(std::move(aim));
            pass_root(into, from, weight);
            break;
        }
        case Kind::ScaleRate:
        case Kind::Synch:
        case Kind::Other:
            visit(ch[0], weight, into, depth + 1);
            break;
        default:
            break;
        }
    }
};

bool pose_whole(const AnimTreeRuntime::Impl* im) {
    return im->local_pose.size() == im->mesh_entry->mesh.bones.size();
}

#if ME_HOST_CHECKS
// Builds the pose at once, as the serial path does, and leaves no other trace.
void check_plan(AnimTreeRuntime::Impl* im, bool root) {
    const auto motion = im->root_motion;
    const bool moves = im->has_root_motion;
    const int yaw = im->playback_yaw;
    build_pose_now(im, true);
    ++pose_chain_check.plans;
    if (root) pose_chain_check.roots += moves != im->has_root_motion || yaw != im->playback_yaw ||
                                        std::memcmp(&motion, &im->root_motion, sizeof motion) != 0;
    im->checked.swap(im->local_pose);
    im->root_motion = motion;
    im->has_root_motion = moves;
    im->playback_yaw = yaw;
}
#endif

// Takes the pose of this moment as a plan. False when only the tree can build
// it: another game, a trace observer.
bool plan_pose(AnimTreeRuntime::Impl* im, bool root) {
    if (pose_chain_slow || !im->is_me() || !im->tree_root || frame_observer()) return false;
    const auto& mesh = im->mesh_entry->mesh;
    if (mesh.bones.empty() || mesh.bones.size() > BoneSet::limit) return false;
    AMR_COUNT_WORK(++n->plans);
    perf::RootZone<perf::RootPose> zone;
    auto& plan = im->plan;
    im->planned = false;
    im->ball_bodies = 0;
    plan.clear();
    plan.mesh = &mesh;
    plan.reference = &im->reference_mesh();
    plan.aim_layout = im->aim_layout;
    plan.comp_to_mesh = im->comp_to_mesh;
    plan.discard_root = discards_root(im);
    plan.swings = im->swing != nullptr;
    if (plan.swings) plan.swing = swing_of(im);
    if (const auto* face = face_moves(im)) plan.face = *face;
    bone_shifts(im, plan.shifts);
    limb_pulls(im, plan.limbs);
    bone_turns(im, plan.turns);
    arm_aims(im, plan.arms);
    head_look(im, plan.look);
    im->playback_yaw = 0;
    auto& memory = im->anim_cache->planning;
    memory.sums.clear();
    memory.masks.assign(im->nodes.size(), PoseScratch::unused);
    PlanWriter writer{im, root, plan, memory};
    writer.visit(im->root_index, 1.f, writer.acquire(), 0);
    const auto& sum = memory.sums.front();
    im->has_root_motion = root && !plan.discard_root && sum.weight > 0.0f;
    im->root_motion = im->has_root_motion
        ? Vec3{sum.delta.x / sum.weight, sum.delta.y / sum.weight, sum.delta.z / sum.weight} : Vec3{0, 0, 0};
    if (im->has_root_motion) im->playback_yaw = ue_round(sum.yaw / sum.weight);
    place_feet(im, plan.feet, [&](const BoneSet& chain) {
        static std::vector<BoneXform> pose;
        pose.resize(mesh.bones.size());
        evaluate_pose(plan, chain, im->anim_cache->pose_work, pose.data());
        return static_cast<const BoneXform*>(pose.data());
    });
#if ME_HOST_CHECKS
    if (pose_chain_check.on) check_plan(im, root);
#endif
    im->leaves.clear();
    im->local_pose.clear();
    im->part.resize(mesh.bones.size());
    im->part_known = {};
    im->sampled_reach = -1.f;
    im->particle_bones_current = im->skinned_valid = false;
    im->pose_pending = im->planned = true;
    return true;
}

// The local transforms of these bones, indexed by bone. Null without a pose.
const BoneXform* local_bones(AnimTreeRuntime::Impl* im, const BoneSet& bones) {
    if (pose_whole(im)) return im->local_pose.data();
    if (!im->planned) return nullptr;
    auto missing = bones.without(im->part_known);
    // A hand that is pulled needs its arm, all above it, and the bone it goes to.
    const auto whole = [&](const LimbPull& limb) {
        if (!missing.has(limb.arm) && !missing.has(limb.forearm) && !missing.has(limb.hand)) return;
        missing.set(limb.arm), missing.set(limb.forearm), missing.set(limb.hand);
        for (int bone : {limb.from, int(limb.arm)})
            for (int b = bone; b >= 0; b = b ? im->mesh_entry->mesh.bones[size_t(b)].parent : -1)
                if (!im->part_known.has(size_t(b))) missing.set(size_t(b));
    };
    for (const auto& foot : im->plan.feet) whole(foot);
    for (auto limb = im->plan.limbs.rbegin(); limb != im->plan.limbs.rend(); ++limb) whole(*limb);
    // An eye is turned from the head, and the head from the chest.
    const auto from_root = [&](int bone) {
        for (int b = bone; b >= 0; b = b ? im->mesh_entry->mesh.bones[size_t(b)].parent : -1)
            if (!im->part_known.has(size_t(b))) missing.set(size_t(b));
    };
    for (const auto& eye : im->plan.look.eyes)
        if (missing.has(eye.bone)) from_root(int(eye.bone));
    if (const auto& look = im->plan.look; look.head.head) {
        if (std::any_of(look.lid_moves.begin(), look.lid_moves.end(), [&](const auto& lid) { return missing.has(lid.bone); }))
            from_root(int(look.head.head)), from_root(int(look.eye_joint));
        if (missing.has(look.head.head)) from_root(int(look.head.head)), from_root(int(look.head.chest));
    }
    for (const auto& shift : im->plan.shifts)
        for (int b = missing.has(shift.bone) ? int(shift.bone) : 0; b > 0;) {
            b = im->mesh_entry->mesh.bones[size_t(b)].parent;
            if (b >= 0 && !im->part_known.has(size_t(b))) missing.set(size_t(b));
        }
    if (missing.any()) {
        AMR_COUNT_WORK(n->add_bones(missing.count(), im->part.size()));
        perf::RootZone<perf::RootPose> zone;
        evaluate_pose(im->plan, missing, im->anim_cache->pose_work, im->part.data());
        im->part_known.add(missing);
#if ME_HOST_CHECKS
        if (pose_chain_check.on) missing.each([&](size_t b) { pose_chain_check.bone(im->checked[b], im->part[b]); });
#endif
    }
    return im->part.data();
}

void build_pose(AnimTreeRuntime::Impl* im) {
    if (!im->planned && !plan_pose(im, false)) return build_pose_now(im);
    local_bones(im, BoneSet::first(im->part.size()));
    im->local_pose.swap(im->part);
    im->planned = im->pose_pending = false;
}

// The pose of this moment, whole or as a plan that gives bone by bone.
void take_pose(AnimTreeRuntime::Impl* im) {
    if (!pose_whole(im) && !im->planned && !plan_pose(im, false)) build_pose_now(im);
}

template<bool InPlace = false>
bool compose_component_bone(AnimTreeRuntime::Impl* im, size_t index, BoneXform* out) {
    const auto& bones = im->mesh_entry->mesh.bones;
    if (index >= bones.size()) return false;
    BoneSet wanted;
    if (im->planned) add_chain(im->mesh_entry->mesh, index, wanted);
    const BoneXform* pose = local_bones(im, wanted);
    if (!pose) return false;
    // One socket/bone query only depends on its ancestry. Keep the exact
    // parent-to-child multiplication and malformed-parent cutoff of the full
    // pose, without evaluating unrelated bones or allocating in the hot path.
    size_t chain[32];
    size_t length = 0;
    while (true) {
        const int parent = bones[index].parent;
        if (parent < 0 || size_t(parent) >= index) break;
        if (length == sizeof(chain) / sizeof(*chain)) {
            std::vector<BoneXform> comp;
            if (im->planned) build_pose(im);
            if (!compose_component_bones(im, &comp, InPlace)) return false;
            *out = comp[chain[0]];
            return true;
        }
        chain[length++] = index;
        index = size_t(parent);
    }
    auto local = [&](size_t i) {
        BoneXform bone = pose[i];
        if constexpr (InPlace)
            if (same_name(bones[i].name, "Bip01")) bone.pos.y = bones[i].ref.pos.y;
        return bone;
    };
    BoneXform bone = local(index);
    while (length) bone = xform_mul(bone, local(chain[--length]));
    *out = bone;
    return true;
}

bool find_bone(const SkelMesh& mesh, Name name, int* index) {
    const std::string n = names().str(name);
    for (size_t i = 0; i < mesh.bones.size(); ++i)
        if (mesh.bones[i].name == n) {
            *index = int(i);
            return true;
        }
    return false;
}

}  // namespace

size_t AnimTreeRuntime::masks_in_body_space() const {
    return valid() ? size_t(std::count_if(impl_->masks.begin(), impl_->masks.end(),
                                          [](const auto& mask) { return mask && !mask->body.empty(); })) : 0;
}
bool AnimTreeRuntime::valid() const { return const_cast<AnimTreeRuntime*>(this)->impl_ && init_runtime(impl_); }

const SkelMesh* AnimTreeRuntime::mesh() const {
    if (!init_runtime(impl_)) return nullptr;
    return &impl_->mesh_entry->mesh;
}

namespace {
constexpr uint8_t kRmmTranslate = 0, kRmmVelocity = 1, kRmmIgnore = 2, kRmmAccel = 3;

void process_root_motion(AnimTreeRuntime::Impl* im, float dt) {
    Object* mesh = im->component;
    World* world = im->world;
    if (!mesh || !world || !mesh->props || dt <= 0.0f) return;
    const uint8_t pending = cached_byte(im, mesh, "PendingRMM", kRmmIgnore);
    if (pending != cached_byte(im, mesh, "OldPendingRMM", kRmmIgnore)) {
        if (cached_byte(im, mesh, "RootMotionMode") != pending) world->set_byte(mesh, "RootMotionMode", pending);
        world->set_byte(mesh, "OldPendingRMM", pending);
    }
    const uint8_t mode = cached_byte(im, mesh, "RootMotionMode");
    const Property* atom = im->root_motion_delta;
    const Property* translation = im->root_motion_translation;
    Vec3 accumulated{0, 0, 0};
    if (translation) std::memcpy(&accumulated, mesh->props + atom->offset + translation->offset, sizeof accumulated);
    Vec3 velocity{0, 0, 0};
    if (im->has_root_motion && mode != kRmmIgnore) {
        Object* owner = im->owner;
        auto rotate = [](Rot3 r, Vec3 v) {
            float x[3], y[3], z[3];
            collision_rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
            return Vec3{v.x * x[0] + v.y * y[0] + v.z * z[0], v.x * x[1] + v.y * y[1] + v.z * z[1],
                        v.x * x[2] + v.y * y[2] + v.z * z[2]};
        };
        auto scaled = [](Vec3 v, Vec3 s, float k) { return Vec3{v.x * s.x * k, v.y * s.y * k, v.z * s.z * k}; };
        // A clip keeps its movement in the axes of the mesh, forward on +Z: RotOrigin turns it to those of the component.
        const auto motion = im->td_bot || im->td_player ? quat_rotate(im->mesh_to_comp, im->root_motion) : im->root_motion;
        Vec3 delta = scaled(motion, cached_vec(im, mesh, "Scale3D"), cached_float(im, mesh, "Scale", 1.0f));
        // A policeman who starts to run turns while the clip carries him, and she looks away while she pulls herself up:
        // the path follows the legs' matrix, not the yaw of the body.
        const Property* legs = (im->td_bot || im->td_player) && world->get_bool(mesh, "bUseLegRotationHack1")
                                   ? world->prop_of(mesh, "LocalToLegRotatedWorld") : nullptr;
        // Without it 00D23916 takes LocalToWorld, the place that the body had after its last tick (me_place_body).
        const bool kept = (im->td_bot || im->td_player) && owner && world->get_object(owner, "Mesh") == mesh;
        if (!legs && !kept) delta = rotate(world->get_rot(mesh, "Rotation"), delta);
        if (owner)
            delta = scaled(delta, cached_vec(im, owner, "DrawScale3D"), cached_float(im, owner, "DrawScale", 1.0f));
        if (legs || kept) {
            float m[4][4];
            if (legs) std::memcpy(m, mesh->props + legs->offset, sizeof m);
            else me_body_place(*world, owner, mesh, m);
            delta = Vec3{delta.x * m[0][0] + delta.y * m[1][0] + delta.z * m[2][0],
                         delta.x * m[0][1] + delta.y * m[1][1] + delta.z * m[2][1],
                         delta.x * m[0][2] + delta.y * m[1][2] + delta.z * m[2][2]};
        } else if (owner) {
            delta = rotate(world->get_rot(owner, "Rotation"), delta);
        }
        const Vec3 accel_scale = cached_vec(im, mesh, "RootMotionAccelScale");
        delta = Vec3{delta.x * accel_scale.x, delta.y * accel_scale.y, delta.z * accel_scale.z};
        accumulated = Vec3{accumulated.x + delta.x, accumulated.y + delta.y, accumulated.z + delta.z};
        velocity = Vec3{delta.x / dt, delta.y / dt, delta.z / dt};
    } else {
        accumulated = Vec3{0, 0, 0};
    }
    if (translation) std::memcpy(mesh->props + atom->offset + translation->offset, &accumulated, sizeof accumulated);
    world->set_vec(mesh, "RootMotionVelocity", velocity);
    if (!im->td_bot && mode == kRmmAccel && im->owner && !animtree_ticks_with_actor(*world, im->owner) &&
        world->is_live(im->owner) && world->pawn_class() && im->owner->is_a(world->pawn_class())) {
        tick_pawn(*world, im->owner, dt);
        tick_alice_special_move(*world, im->owner, dt);
    }
    // 00D24D64: a policeman nobody has seen for a second keeps the mode of his
    // last clip. The next one that carries him then holds him for one tick.
    if (im->td_bot && !cached_bool(im, mesh, "bUpdateSkelWhenNotRendered") &&
        world->get_float(im->owner, "LastRenderTime") <= world->get_float(world->world_info(), "TimeSeconds") - 1.f)
        return;
    if (world->is_live(mesh) && mode != cached_byte(im, mesh, "PreviousRMM", kRmmIgnore))
        world->set_byte(mesh, "PreviousRMM", mode);
}

// 0x00d23c5d: with RMRM_RotateActor the turn of the clip goes to the owner of
// the mesh, to what he wants to face and to his controller. Policemen and Faith
// alike: the PC does not ask whose mesh it is.
bool clips_turn(const AnimTreeRuntime::Impl* im) { return im->td_bot || im->td_player; }
void turn_with_clip(AnimTreeRuntime::Impl* im, float dt) {
    const int yaw = std::exchange(im->playback_yaw, 0);
    auto& w = *im->world;
    Object* pawn = im->owner;
    if (!yaw || dt <= 0.f || !im->has_root_motion || !w.is_live(pawn) || get_object(pawn, "Mesh") != im->component ||
        get_byte(im->component, "RootMotionRotationMode") != 1) return;
    auto rotation = w.get_rot(pawn, "Rotation");
    rotation.yaw = int16_t(rotation.yaw + yaw);
    w.set_rot(pawn, "Rotation", rotation);
    w.set_rot(pawn, "DesiredRotation", rotation);
    if (Object* controller = get_object(pawn, "Controller")) {
        auto facing = w.get_rot(controller, "Rotation");
        facing.yaw = rotation.yaw;
        w.set_rot(controller, "Rotation", facing);
        if (get_bool(controller, "bForceDesiredRotation")) w.set_rot(controller, "DesiredRotation", rotation);
    }
}
}  // namespace

// Mirror's Edge steps a pawn in his own tick, with the delta his mesh took
// one tick before (00D23E73 only stores the mode, 00EFC460 consumes): the first
// tick of a clip keeps the speed of before, the first one after it still moves.
bool animtree_drives_pawn_physics(World& world, Object* pawn) {
    if (animtree_ticks_with_actor(world, pawn)) return false;
    Object* mesh = pawn && pawn->props ? get_object(pawn, "Mesh") : nullptr;
    return mesh && get_byte(mesh, "RootMotionMode") == kRmmAccel && get_object(pawn, "Controller") &&
           get_object(mesh, "AnimTreeTemplate") && world.is_live(pawn);
}

void AnimTreeRuntime::reset_trace_clock() {
    impl_->trace_time = 0.f;
    impl_->frame = 0;
}

void AnimTreeRuntime::clear_trace_weights() {
    impl_->leaves.clear();
}

// A body starts from the pose of the previous tick (PC 0x00d24b60: nodes and
// their scripts, then bones, then only the bodies still fixed follow them).
// Take a deferred pose before the nodes move when this tick can release it:
// the pawn is already dead, or a clip that calls OnAnimEnd finishes, which is
// where TdMove_Disarmed kills. A two-step horizon also covers a clip
// finishing on a rounded step boundary.
static bool can_release_this_tick(AnimTreeRuntime::Impl* im, float dt) {
    if (get_int(im->owner, "Health") <= 0) return true;
    for (const auto& entry : im->sequence_ticks) {
        const auto& fields = *entry.fields;
        if (read_bool(entry.node, fields.actor_end) && read_bool(entry.node, fields.playing) &&
            me_time_left(im, entry.index) <= 2.f * dt) return true;
    }
    return false;
}

// The controls of the bones, after the nodes. The namespace of the file has no name, the tests include it.
namespace {
void me_tick_controls(AnimTreeRuntime::Impl* im, float dt) {
    const auto tick_control = [&](Object* control, auto strength, auto aim, auto blend) {
        tick_strength(control, strength, aim, blend, dt);
    };
    for (auto* control : {im->swing, im->swing_root})
        if (control) tick_control(control, im->swing_strength, im->swing_target, im->swing_left);
    const auto& fields = im->control_fields;
    const auto weight_of = [&](const std::vector<int>& strength_nodes) {  // 00D132A0
        float weight = 0.f;
        for (const int ni : strength_nodes)
            if (im->node_relevant[size_t(ni)])
                weight += read_float(im->nodes[size_t(ni)], im->node_props[size_t(ni)].tick->weight);
        return std::min(weight, 1.f);
    };
    for (auto& control : im->limb_controls) {
        using Kind = AnimTreeRuntime::Impl::LimbControl::Kind;
        if (control.kind == Kind::Grip) tick_grip(im, control);
        if (!control.strength_nodes.empty()) {
            const float weight = weight_of(control.strength_nodes);
            write_float(control.object, fields.strength, weight);
            write_float(control.object, fields.target, weight);
        }
        tick_control(control.object, fields.strength, fields.target, fields.left);
        if (control.kind == Kind::Recoil) tick_recoil(control, dt);
        if (control.kind == Kind::Wall) tick_wall_hand(im, control, dt);
    }
    for (const auto& control : im->foot_controls) {
        if (!control.strength_nodes.empty()) {
            const float weight = weight_of(control.strength_nodes);
            write_float(control.object, fields.strength, weight);
            write_float(control.object, fields.target, weight);
        }
        tick_control(control.object, fields.strength, fields.target, fields.left);
    }
    for (const auto& control : im->shift_controls)
        tick_control(control.object, fields.strength, fields.target, fields.left);
    tick_arms(im, dt);
    for (auto* control : {im->head_pitch, im->head_yaw})
        if (control) tick_control(control, fields.strength, fields.target, fields.left);
    for (const auto& eye : im->eye_controls)
        if (eye.ticks) tick_control(eye.object, fields.strength, fields.target, fields.left);
    for (const auto& lid : im->lid_controls) tick_control(lid.object, fields.strength, fields.target, fields.left);
    for (const auto& control : im->turn_controls) {
        if (!control.ticks) continue;
        if (!control.spring) tick_noise(im, control.object, dt);
        else if (!tick_spring(im, control.object, dt)) continue;
        if (!control.strength_nodes.empty()) {
            const float weight = weight_of(control.strength_nodes);
            write_float(control.object, fields.strength, weight);
            write_float(control.object, fields.target, weight);
        }
        tick_control(control.object, fields.strength, fields.target, fields.left);
    }
}

void push_bodies(AnimTreeRuntime::Impl* im, const SkelMesh& mesh) {
    for (const auto& push : im->pushes)
        im->ragdoll->add_impulse(mesh, push.bone.none() ? std::string() : names().str(push.bone), push.point,
                                 push.impulse, push.velocity_change);
}
}  // namespace

const MeRagdoll* AnimTreeRuntime::ragdoll() const { return impl_->ragdoll.get(); }
MeRagdoll* AnimTreeRuntime::ragdoll() { return impl_->ragdoll.get(); }

// UPhysicsAssetInstance::SetAllBodiesFixed (PC 00BD7590)
void AnimTreeRuntime::hold_bodies(bool hold) {
    impl_->bodies_held = hold;
    impl_->bodies_apart.clear();
}

// UPhysicsAssetInstance::SetNamedBodiesFixed (PC 00BD8780)
void AnimTreeRuntime::hold_bodies(bool hold, const std::vector<Name>& bones, bool others_opposite) {
    if (others_opposite) {
        impl_->bodies_held = !hold;
        impl_->bodies_apart = bones;
        return;
    }
    auto& apart = impl_->bodies_apart;
    for (const Name bone : bones) {
        const auto at = std::find(apart.begin(), apart.end(), bone);
        if (hold == impl_->bodies_held) { if (at != apart.end()) apart.erase(at); }
        else if (at == apart.end()) apart.push_back(bone);
    }
}

// The PC pushes a body at once and forgets a push on one that a script holds (its kinematic flag, 00D45A1B). Ours start
// with the tick that follows the script which let them go: a push waits for that tick, and never for a later one.
void AnimTreeRuntime::push_body(Name bone, const Vec3& point, const Vec3& impulse, bool velocity_change) {
    const auto& apart = impl_->bodies_apart;
    const bool held = impl_->bodies_held != (std::find(apart.begin(), apart.end(), bone) != apart.end());
    if (!held) impl_->pushes.push_back({bone, point, impulse, velocity_change});
}

// The look point on the neck of the sparring partner, the lamp of a policeman, the bag in her hand.
void AnimTreeRuntime::place_attached() {
    if (!impl_->owner_attached || !impl_->world->is_live(impl_->owner)) return;
    const auto& attached = *reinterpret_cast<const ScriptArray*>(impl_->owner->props + impl_->owner_attached->offset);
    if (attached.num) me_place_attached(*impl_->world, attached, impl_->component);
}

namespace {
bool unseen_mesh(AnimTreeRuntime::Impl* im) {
    if (!im->is_me() || im->td_pawn_slots() || !im->foot_controls.empty() ||
        !im->world->is_live(im->owner))
        return false;
    // A held weapon follows its wearer. First-person meshes may never
    // receive a render stamp, even when they fill the screen.
    Object* actor = im->on_weapon ? state_pawn(im) : nullptr;
    if (actor && class_is(actor, "TdPlayerPawn")) return false;
    if (!actor) actor = im->owner;
    const auto now = im->world->get_float(im->world->world_info(), "TimeSeconds");
    if (!defer_unseen_pose(now, im->world->get_float(actor, "LastRenderTime"),
                           cached_bool(im, im->component, "bUpdateSkelWhenNotRendered"))) return false;
    // Planning publishes AnimSeq even on a stopped node. Let it resolve
    // any changed clip before deferring the next pose.
    for (size_t i = 0; i < im->has_sequence.size(); ++i) {
        if (!im->has_sequence[i]) continue;
        const auto name = read_name(node_object(im, int(i)), im->node_props[i].anim_seq_name);
        if (name != im->node_sequence_name[i] || (!name.none() && !im->node_sequences[i])) return false;
    }
    return true;
}
}  // namespace

void AnimTreeRuntime::tick(float dt) {
    if (!init_runtime(impl_)) return;
    post_init_tree(impl_);
    if (impl_->is_me() && impl_->td_bot && impl_->pose_pending && !impl_->ragdoll &&
        impl_->component == get_object(impl_->owner, "Mesh3p") && can_release_this_tick(impl_, dt))
        take_pose(impl_);
    impl_->tick_dt = dt;
    impl_->trace_time += dt;
    ++impl_->frame;
    ++impl_->blend_tick;
    update_owner_state(impl_);
    if (impl_->is_me()) {
        me_tick_anim_nodes(impl_, dt);
        me_tick_controls(impl_, dt);
    } else {
        std::fill(impl_->tick_weights.begin(), impl_->tick_weights.end(), -1.0f);
        update_selectors(impl_);
        if (impl_->tree_root) visit_weights(impl_, node_index(impl_, impl_->tree_root), 1.0f, 0);
        advance_sequences(impl_, dt);
    }
    auto* mesh = impl_->component;
    // A fully released cop still ticks slot clocks and notifies. The
    // animation graph must not blend the corpse back to the armed idle.
    const bool released = impl_->td_bot && cached_float(impl_, mesh, "PhysicsWeight") >= 1.f &&
                          get_int(impl_->owner, "Health") <= 0 && mesh == get_object(impl_->owner, "Mesh3p");
    if (!released) impl_->ragdoll.reset();
    if (released) {
        const auto& skeleton = impl_->mesh_entry->mesh;
        if (!impl_->ragdoll) {
            if (!pose_whole(impl_)) build_pose(impl_);
            // An unsupported rig keeps the final pose. Try binding once
            // per death, even if an asset is missing or incomplete.
            impl_->ragdoll = std::make_unique<MeRagdoll>();
            impl_->ragdoll->start(*impl_->world, mesh, skeleton, impl_->local_pose);
            push_bodies(impl_, skeleton);
        } else {
            push_bodies(impl_, skeleton);
            impl_->ragdoll->advance(*impl_->world, mesh, skeleton, dt, impl_->local_pose);
        }
        impl_->particle_bones_current = impl_->skinned_valid = false;
        impl_->pose_pending = impl_->has_root_motion = false;
    } else {
        const uint8_t wanted = cached_byte(impl_, mesh, "PendingRMM", kRmmIgnore);
        const bool changes = wanted != cached_byte(impl_, mesh, "OldPendingRMM", kRmmIgnore);
        const uint8_t mode = cached_byte(impl_, mesh, "RootMotionMode");
        impl_->planned = false;
        const bool turns = clips_turn(impl_) && cached_byte(impl_, mesh, "RootMotionRotationMode") == 1;
        // Bots already defer this work. Other meshes use the PC visibility
        // clock (00D24B60) after the graph, controls and notifies have run.
        const bool may_defer = !frame_observer() && mode == kRmmIgnore && !changes && !turns;
        const bool unseen = may_defer && defer_unseen && unseen_mesh(impl_);
        if (may_defer && (impl_->td_bot || unseen)) {
            // With ignored root motion, defer only per-bone sampling until
            // a script, effect or draw needs it. Pending mode changes and
            // trace observers still need a full evaluation here.
            if (unseen) {
                impl_->playback_yaw = 0;
                impl_->leaves.clear();
                face_moves(impl_);  // the face has its own audio clock
                impl_->skinned_valid = false;
                impl_->sampled_reach = -1.f;
            }
            impl_->local_pose.clear();
            impl_->particle_bones_current = false;
            impl_->has_root_motion = false;
            impl_->pose_pending = true;
            impl_->ball_bodies = 0;
        } else if (!plan_pose(impl_, turns || (changes ? wanted : mode) != kRmmIgnore)) {
            build_pose_now(impl_);
        }
    }
    impl_->pushes.clear();
    process_root_motion(impl_, dt);
    if (clips_turn(impl_)) turn_with_clip(impl_, dt);
    place_attached();
    if (frame_observer()) {
        const int every = trace_every();
        if (every <= 0 || impl_->frame == 1 || impl_->frame % every == 0) {
            AnimFrameTrace t;
            t.frame = impl_->frame;
            t.time = impl_->trace_time;
            t.movement_state = impl_->movement;
            t.speed = impl_->speed;
            t.component = impl_->component;
            t.leaves = impl_->leaves;
            if (trace_want_pose()) {
                Vec3 lo, hi;
                skin_pose(impl_, &t.vertices, &lo, &hi, trace_in_place());
            }
            frame_observer()(t);
        }
    }
}

// PC login looks up graph nodes before a skinned pose is available. A graph
// alone is not enough for valid(), tick(), or any geometry query.
bool AnimTreeRuntime::graph_ready() const {
    if (impl_->component && impl_->world->linker().profile() == GameProfile::MirrorsEdge)
        return init_graph(impl_);
    return init_runtime(impl_);
}

Object* AnimTreeRuntime::find_node(Name node_name) const {
    if (!graph_ready()) return nullptr;
    for (Object* n : impl_->nodes)
        if (get_name(n, "NodeName") == node_name) return n;
    return nullptr;
}

Object* AnimTreeRuntime::find_skel_control(Name control_name) const {
    if (!graph_ready()) return nullptr;
    for (size_t ni = 0; ni < impl_->nodes.size(); ++ni) {
        Object* n = impl_->nodes[ni];
        if (impl_->kinds[ni] != Kind::SkelControl) continue;
        if (get_name(n, "ControlName") == control_name) return n;
    }
    return nullptr;
}

const std::string* AnimTreeRuntime::placed_turn_bone(size_t index) const {
    return index < impl_->placed_turns.size() ? &impl_->placed_turns[index].bone : nullptr;
}

// MirrorsEdge.exe RVA 0x009134C0 (VA 0x00D134C0), additive actor space.
// The component-to-actor transform includes the mesh import rotation.
// Keep the original bone origin (00D135BC..00D13618).
void AnimTreeRuntime::apply_placed_turn(size_t index, Rot3 import, Quat parent, BoneXform& local) const {
    const auto& binding = impl_->placed_turns[index];
    const float strength = binding.strength.read(binding.control, 0.f);
    const auto r = binding.rotation.read(binding.control, Rot3{});
    if (strength <= 1.e-5f || !((r.pitch | r.yaw | r.roll) & 0xfffc)) return;
    const auto component = quat_from_rot(impl_->component_turn.read(impl_->component, Rot3{}));
    const auto axes = quat_mul(component, quat_mul(quat_from_rot(import), parent));
    const auto turned = quat_mul(quat_from_rot(r), quat_mul(axes, local.rot));
    const auto target = quat_mul({-axes.x, -axes.y, -axes.z, axes.w}, turned);
    local.rot = strength >= 1.f ? target : anim_rotation(local.rot, target, strength, true);
}

Object* AnimTreeRuntime::find_sequence(Name sequence_name) const {
    return find_sequence_object(impl_->component, sequence_name, impl_->anim_cache);
}

// USkeletalMeshComponent::UpdateAnimations (0x00d1b980) refreshes an
// existing tree in place. A later set can override a clip by name without
// a SetAnim call. Preserve sequence clocks, blends and root motion.
void AnimTreeRuntime::update_animations() {
    if (!impl_->init_ok) return;
    if (impl_->is_me()) {
        // USkeletalMeshComponent::UpdateAnimations (0x00d1b980) increments TickTag
        // and calls SetAnim(AnimSeqName) on every sequence (including previously
        // unresolved ones), gating TdAnimNodeSequence on W == 0 || bUpdateSequenceOnAnimSetsUpdated.
        ++impl_->pc_tick_tag;
        write_int(impl_->component, impl_->tick_tag, int32_t(impl_->pc_tick_tag));
        for (const auto& entry : impl_->tick_order) {
            const size_t i = size_t(entry.index);
            Object* node = entry.node;
            if (impl_->node_tick_tag[i] == impl_->pc_tick_tag) continue;
            impl_->node_tick_tag[i] = impl_->pc_tick_tag;
            write_int(node, entry.fields->tag, int32_t(impl_->pc_tick_tag));
            if (!impl_->has_sequence[i]) continue;
            if (entry.fields->td_sequence) {
                const float w = impl_->tick_weights[i] > 0.f ? impl_->tick_weights[i] : 0.f;
                if (w != 0.f && !cached_bool(impl_, node, "bUpdateSequenceOnAnimSetsUpdated"))
                    continue;
            }
            const Name name = read_name(node, impl_->node_props[i].anim_seq_name);
            set_anim(node, name);
        }
        return;
    }
    for (int ni : impl_->sequence_order) {
        const size_t i = size_t(ni);
        auto* node = impl_->nodes[i];
        // Unresolved leaves will already use the new list on first access.
        if (!impl_->node_sequences[i]) continue;
        // UTdAnimNodeSequence (0x0120dfa0) can keep a playing take bound
        // until it fades out, even when the pawn changes weapons.
        if (impl_->tick_weights[i] > 0.f && class_is(node, "TdAnimNodeSequence") &&
            !cached_bool(impl_, node, "bUpdateSequenceOnAnimSetsUpdated")) continue;
        const Name name = read_name(node, impl_->node_props[i].anim_seq_name);
        auto* sequence = find_sequence(name);
        if (sequence != impl_->node_sequences[i] || name != impl_->node_sequence_name[i])
            cache_node_sequence(impl_, i, name, sequence);
    }
}

float AnimTreeRuntime::node_weight(Object* node) const {
    const int ni = node_index(impl_, node);
    if (ni < 0 || size_t(ni) >= impl_->tick_weights.size()) return 0.f;
    return std::max(0.f, impl_->tick_weights[size_t(ni)]);
}

namespace {

// UAnimNodeSequence::SetPosition (0x00d04500): clamps to [0, float(L + 0.0001)]
// with no loop wrap, fires notifies before committing CurrentTime, updates
// PreviousTime only when !fire_notifies.
void me_set_position(AnimTreeRuntime::Impl* im, int ni, AnimSequenceState& st, float time, bool fire_notifies) {
    Object* node = im->nodes[size_t(ni)];
    Object* q = sequence_for_node(im, ni);
    const float len = q ? me_seq_length(im, ni, q) : 0.f;
    const float hi = float(double(q ? len : 0.f) + 0.0001);
    float target = (time >= 0.f) ? time : 0.f;
    target = (hi >= target) ? target : hi;
    const float old_t = get_float(node, "CurrentTime", st.time);
    st.time = old_t;
    const float d = target - old_t;
    const float w = im->tick_weights[size_t(ni)] > 0.f ? im->tick_weights[size_t(ni)] : 0.f;
    if (fire_notifies && d > 0.f && !get_bool(node, "bNoNotifies") &&
        w >= get_float(node, "NotifyWeightThreshold", 0.f) && q) {
        me_issue_notifies(im, ni, q, d);
    }
    st.time = target;
    set_float(node, "CurrentTime", target);
    if (!fire_notifies) {
        st.prev_time = target;
        set_float(node, "PreviousTime", target);
    }
}

AnimSequenceState* seq_state(AnimTreeRuntime::Impl* im, Object* node) {
    const int ni = node_index(im, node);
    if (ni >= 0 && im->has_sequence[size_t(ni)]) return &im->seq_states[size_t(ni)];
    return nullptr;
}

void sync_sequence_length(AnimTreeRuntime::Impl* im, Object* node, AnimSequenceState* st) {
    Object* seq_object = sequence_for_node(im, node_index(im, node));
    if (!seq_object) {
        st->length = 0.0f;
        return;
    }
    SeqBinding* entry = nullptr;
    if (ensure_node_sequence(im, node_index(im, node), seq_object, &entry))
        st->length = entry->seq.length;
}

}  // namespace

bool AnimTreeRuntime::play_anim(Object* node, bool loop, float rate, bool rate_given, float start,
                                bool start_given) {
    if (!init_runtime(impl_)) return false;
    AnimSequenceState* st = seq_state(impl_, node);
    if (!st) return false;
    if (impl_->is_me()) {
        // UAnimNodeSequence::PlayAnim (0x00d02c10) + UTdAnimNodeSequence (0x0120dfd0).
        const float actual_start =
            (class_is(node, "TdAnimNodeSequence") && get_bool(node, "bLoopingWithNotify"))
                ? get_float(node, "CurrentTime", st->time)
                : (start_given ? start : 0.f);
        const float actual_rate = rate_given ? rate : 1.f;
        st->time = actual_start;
        st->prev_time = actual_start;
        st->rate = actual_rate;
        st->looping = loop;
        st->playing = true;
        set_float(node, "CurrentTime", actual_start);
        set_float(node, "PreviousTime", actual_start);
        set_float(node, "Rate", actual_rate);
        set_bool(node, "bLooping", loop);
        set_bool(node, "bPlaying", true);
        if (get_bool(node, "bForceRefposeWhenNotPlaying") &&
            get_int(impl_->component, "bForceRefpose") != 0) {
            set_int(impl_->component, "bForceRefpose", 0);
        }
        if (get_bool(node, "bCauseActorAnimPlay") && impl_->owner) {
            impl_->world->event_parms(impl_->owner, "OnAnimPlay", [node](Function* fn, uint8_t* parms) {
                for (Property* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                    if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
                        std::memcpy(parms + p->offset, &node, sizeof node);
                        break;
                    }
                }
            });
        }
        return true;
    }
    sync_sequence_length(impl_, node, st);
    st->looping = loop;
    if (rate_given && rate != 0.0f) st->rate = rate;
    st->time = start_given ? std::max(0.0f, std::min(start, st->length)) : 0.0f;
    st->playing = true;
    set_bool(node, "bLooping", loop);
    set_bool(node, "bPlaying", true);
    set_float(node, "Rate", st->rate);
    set_float(node, "CurrentTime", st->time);
    return true;
}

bool AnimTreeRuntime::replay_anim(Object* node) {
    return play_anim(node, true, 0.0f, false, 0.0f, false);
}

bool AnimTreeRuntime::stop_anim(Object* node) {
    AnimSequenceState* st = seq_state(impl_, node);
    if (!st) return false;
    if (impl_->is_me()) {
        // UAnimNodeSequence::StopAnim (0x00d023c0): clears ONLY bPlaying,
        // preserving CurrentTime, PreviousTime, Rate and bLooping.
        st->playing = false;
        set_bool(node, "bPlaying", false);
        return true;
    }
    st->stop();
    set_bool(node, "bPlaying", false);
    set_float(node, "CurrentTime", 0.0f);
    return true;
}

bool AnimTreeRuntime::set_anim(Object* node, Name sequence_name) {
    if (!init_runtime(impl_)) return false;
    AnimSequenceState* st = seq_state(impl_, node);
    if (!st) return false;
    if (impl_->is_me()) {
        // UAnimNodeSequence::SetAnim (0x00d04450): ignores different name while
        // issuing notifies, clears Q and AnimLinkupIndex=-1, resolves on non-None
        // with SkeletalMesh, and preserves CurrentTime/PreviousTime/bPlaying.
        const int ni = node_index(impl_, node);
        const Name cur_name = get_name(node, "AnimSeqName");
        if (ni >= 0 && (impl_->node_issuing_notifies[size_t(ni)] || get_bool(node, "bIsIssuingNotifies")) &&
            sequence_name != cur_name)
            return false;
        set_name(node, "AnimSeqName", sequence_name);
        cache_node_sequence(impl_, size_t(ni), sequence_name, nullptr);
        set_int(node, "AnimLinkupIndex", -1);
        st->length = 0.0f;
        Object* seq_object = nullptr;
        if (!sequence_name.none() && impl_->component && get_object(impl_->component, "SkeletalMesh")) {
            seq_object = find_sequence_object(impl_->component, sequence_name, impl_->anim_cache);
            if (seq_object) {
                cache_node_sequence(impl_, size_t(ni), sequence_name, seq_object);
                set_int(node, "AnimLinkupIndex", 0);
                me_seq_length(impl_, ni, seq_object);
            }
        }
        return sequence_name.none() || seq_object != nullptr;
    }
    Object* seq_object = find_sequence_object(impl_->component, sequence_name, impl_->anim_cache);
    if (impl_->td_player && !sequence_name.none() && !seq_object) return false;
    set_name(node, "AnimSeqName", sequence_name);
    const int ni = node_index(impl_, node);
    cache_node_sequence(impl_, size_t(ni), sequence_name, seq_object);
    st->finishing_slot = false;
    st->time = 0.0f;
    st->playing = true;
    st->length = 0.0f;
    sync_sequence_length(impl_, node, st);
    set_bool(node, "bPlaying", true);
    set_float(node, "CurrentTime", 0.0f);
    return true;
}

bool AnimTreeRuntime::set_position(Object* node, float time, bool fire_notifies) {
    if (!init_runtime(impl_)) return false;
    AnimSequenceState* st = seq_state(impl_, node);
    if (!st) return false;
    if (impl_->is_me()) {
        me_set_position(impl_, node_index(impl_, node), *st, time, fire_notifies);
        return true;
    }
    sync_sequence_length(impl_, node, st);
    const float old = st->time;
    st->set_position(time);
    set_float(node, "CurrentTime", st->time);
    if (fire_notifies) {
        Object* seq_object = sequence_for_node(impl_, node_index(impl_, node));
        if (seq_object) dispatch_notifies(impl_, node, seq_object, old, st->time, st->length, st->looping);
    }
    return true;
}

float AnimTreeRuntime::playback_length(Object* node) const {
    AnimSequenceState* st = seq_state(impl_, node);
    if (!st) return 0.0f;
    if (impl_->is_me()) return me_playback_length(impl_, node_index(impl_, node));
    sync_sequence_length(impl_, node, st);
    const float rate = st->rate != 0.0f ? std::fabs(st->rate) : 1.0f;
    return st->length / rate;
}

float AnimTreeRuntime::normalized_position(Object* node) const {
    AnimSequenceState* st = seq_state(impl_, node);
    if (!st) return 0.0f;
    if (impl_->is_me()) return me_normalized_position(impl_, node_index(impl_, node));
    sync_sequence_length(impl_, node, st);
    return st->length > 0.0f ? st->time / st->length : 0.0f;
}

float AnimTreeRuntime::time_left(Object* node) const {
    AnimSequenceState* st = seq_state(impl_, node);
    if (!st) return 0.0f;
    if (impl_->is_me()) return me_time_left(impl_, node_index(impl_, node));
    sync_sequence_length(impl_, node, st);
    return std::max(0.0f, st->length - st->time);
}

float AnimTreeRuntime::global_play_rate(Object* node) const {
    AnimSequenceState* st = seq_state(impl_, node);
    if (!st) return 0.0f;
    if (impl_->is_me()) return me_global_play_rate(impl_, node_index(impl_, node));
    return st->rate * impl_->global_rate;
}

bool AnimTreeRuntime::set_active_move(Object* node, int child, bool force) {
    if (!init_runtime(impl_)) return false;
    const int ni = node_index(impl_, node);
    if (ni < 0 || impl_->children[size_t(ni)].empty()) return false;
    const auto& fields = *impl_->node_props[size_t(ni)].tick;
    if (!force && read_int(node, fields.active_child) == child) return false;
    return set_active_child(node, child, td_blend_time(fields, node, child));
}

bool AnimTreeRuntime::set_active_child(Object* node, int child_index, float blend_time) {
    if (!init_runtime(impl_)) return false;
    const int ni = node_index(impl_, node);
    if (ni < 0 || !impl_->has_blend[size_t(ni)]) return false;
    if (impl_->is_me()) {
        // UAnimNodeBlendList::SetActiveChild (0x00cf13a0): normalizes invalid
        // index to 0, writes one-hot TargetWeight, snaps weights iff blend_time == 0,
        // stores unscaled BlendTimeToGo (including negative), and plays child if bPlayActiveChild.
        auto& blend = impl_->blends[size_t(ni)];
        const int idx = (child_index >= 0 && child_index < blend.child_count) ? child_index : 0;
        blend.target = idx;
        blend.blend_time = blend_time;
        blend.blend_left = blend_time;
        me_sync_blend_targets(node, blend, impl_->node_props[size_t(ni)].tick->targets);
        set_float(node, "BlendTimeToGo", blend_time);
        set_int(node, "ActiveChildIndex", idx);
        if (blend_time == 0.f) {
            std::fill(blend.weight.begin(), blend.weight.end(), 0.f);
            if (idx < blend.child_count) blend.weight[size_t(idx)] = 1.f;
            sync_td_slot_weights(node, blend);
        }
        if (get_bool(node, "bPlayActiveChild") && size_t(idx) < impl_->children[size_t(ni)].size()) {
            Object* ch = impl_->children[size_t(ni)][size_t(idx)];
            if (seq_state(impl_, ch))
                play_anim(ch, get_bool(ch, "bLooping"), get_float(ch, "Rate", 1.f), true, 0.f, true);
        }
        return true;
    }
    impl_->blends[size_t(ni)].set_target(child_index, blend_time);
    return true;
}

bool AnimTreeRuntime::set_blend(Object* node, float target, float blend_time) {
    if (!init_runtime(impl_)) return false;
    const int ni = node_index(impl_, node);
    if (ni < 0 || !impl_->has_blend[size_t(ni)] || impl_->kinds[size_t(ni)] != Kind::Blend) return false;
    set_blend_target(node, impl_->blends[size_t(ni)], *impl_->node_props[size_t(ni)].tick, target, blend_time);
    return true;
}

float AnimTreeRuntime::play_custom_anim(Object* node, Name anim_name, float rate, float blend_in,
                                        float blend_out, bool looping, bool override_anim,
                                        float start) {
    if (!init_runtime(impl_)) return 0.0f;
    const int ni = node_index(impl_, node);
    if (impl_->is_me()) {
        // UAnimNodeSlot::PlayCustomAnim (PC 0x00cf67a0).
        if (ni < 0 || !impl_->has_blend[size_t(ni)] || impl_->kinds[size_t(ni)] != Kind::Slot ||
            anim_name.none() || rate == 0.f)
            return 0.f;
        const auto& children = impl_->children[size_t(ni)];
        const auto& blend = impl_->blends[size_t(ni)];
        int idx = get_int(node, "CustomChildIndex");
        if (idx < 1 || blend_in > 0.f) {
            // 0x00cefe70: scans indices 1..N-1 for first then strict lower Weight, breaking on <= 1e-5f.
            int best = -1;
            float least = 0.f;
            for (size_t i = 1; i < children.size(); ++i) {
                const float w = blend.weight_of(int(i));
                if (best < 0 || w < least) {
                    best = int(i);
                    least = w;
                    if (least <= 1.e-5f) break;
                }
            }
            if (best >= 1) {
                idx = best;
                set_int(node, "CustomChildIndex", idx);
            }
        }
        if (idx < 1 || size_t(idx) >= children.size()) return 0.f;
        Object* seq_node = children[size_t(idx)];
        AnimSequenceState* st = seq_state(impl_, seq_node);
        if (!st) return 0.f;
        const int seq_ni = node_index(impl_, seq_node);
        Object* q = sequence_for_node(impl_, seq_ni);
        const bool same_playing = !override_anim && get_bool(seq_node, "bPlaying", st->playing) &&
                                  get_bool(seq_node, "bLooping", st->looping) == looping &&
                                  get_name(seq_node, "AnimSeqName") == anim_name && q != nullptr;
        if (!same_playing) {
            if (get_name(seq_node, "AnimSeqName") != anim_name || !q) set_anim(seq_node, anim_name);
            q = impl_->node_sequences[size_t(seq_ni)];
            if (!q) return 0.f;
            const float len = me_seq_length(impl_, seq_ni, q);
            play_anim(seq_node, looping, rate, true, rate > 0.f ? 0.f : len, true);
        }
        impl_->slot_sequence[size_t(ni)] = seq_node;
        me_set_slot_target(impl_, size_t(ni), idx, blend_in);
        set_bool(node, "bIsPlayingCustomAnim", true);
        set_float(node, "PendingBlendOutTime", looping ? -1.f : blend_out);
        // 0x00cf31b0(false): clears bCauseActorAnimEnd on ALL sequence children from index 1.
        for (size_t i = 1; i < children.size(); ++i) {
            if (seq_state(impl_, children[i])) set_bool(children[i], "bCauseActorAnimEnd", false);
        }
        return me_playback_length(impl_, seq_ni);
    }
    Object* seq_node = custom_sequence(node);
    if (impl_->td_pawn_slots()) {
        if (ni < 0 || node->package || !impl_->has_blend[size_t(ni)] ||
            impl_->kinds[size_t(ni)] != Kind::Slot || anim_name.none() || rate == 0.f)
            return 0.f;
        if (seq_node && get_bool(node, "bIsPlayingCustomAnim") && !override_anim &&
            get_name(seq_node, "AnimSeqName") == anim_name && get_bool(seq_node, "bPlaying"))
            return playback_length(seq_node);
        // GOG 0x00cefe70: channel zero is the source. Keep the outgoing
        // sequence and its time alive when another clip blends over it.
        if (!seq_node || blend_in > 0.f) {
            const auto& children = impl_->child_indices[size_t(ni)];
            const auto& blend = impl_->blends[size_t(ni)];
            float least = 2.f;
            seq_node = nullptr;
            for (size_t i = 1; i < children.size(); ++i) {
                const int ci = children[i];
                if (ci < 0 || !impl_->has_sequence[size_t(ci)] || blend.weight[i] >= least) continue;
                seq_node = node_object(impl_, ci);
                least = blend.weight[i];
                if (least < 1.e-5f) break;
            }
        }
    } else if (!seq_node && ni >= 0) {
        // Find a sequence child (the last child is the custom sequence in the
        // standard AnimNodeSlot template).
        for (int ci : impl_->child_indices[size_t(ni)])
            if (ci >= 0 && impl_->kinds[size_t(ci)] == Kind::Sequence) seq_node = node_object(impl_, ci);
    }
    if (!seq_node) {
        impl_->world->note_once("animtree: AnimNodeSlot has no sequence child; custom anim dropped");
        return 0.0f;
    }
    AnimSequenceState* st = seq_state(impl_, seq_node);
    if (!st) return 0.0f;
    if (!impl_->td_pawn_slots() && !override_anim && get_name(seq_node, "AnimSeqName") == anim_name && st->playing)
        return playback_length(seq_node);
    if (!set_anim(seq_node, anim_name)) return 0.f;
    if (ni >= 0) impl_->slot_sequence[size_t(ni)] = seq_node;
    st->looping = looping;
    if (rate != 0.0f) st->rate = rate;
    st->time = std::max(0.0f, std::min(start, st->length));
    if (impl_->td_pawn_slots() && rate < 0.f && start == 0.f) st->time = st->length;
    st->prev_time = st->time;
    st->playing = true;
    set_bool(seq_node, "bLooping", looping);
    set_bool(seq_node, "bPlaying", true);
    set_float(seq_node, "Rate", st->rate);
    set_float(seq_node, "CurrentTime", st->time);
    if (ni >= 0 && impl_->has_blend[size_t(ni)]) {
        int index = 0;
        const auto& children = impl_->children[size_t(ni)];
        for (size_t i = 0; i < children.size(); ++i)
            if (children[i] == seq_node) index = int(i);
        if (impl_->td_pawn_slots()) {
            for (size_t i = 1; i < children.size(); ++i) {
                if (children[i] == seq_node) continue;
                if (auto* old = seq_state(impl_, children[i])) {
                    old->finishing_slot = false;
                    set_bool(children[i], "bCauseActorAnimEnd", false);
                }
            }
            set_int(node, "CustomChildIndex", index);
            set_float(node, "PendingBlendOutTime", looping ? -1.f : blend_out);
            set_td_slot_target(impl_, size_t(ni), index, blend_in);
        } else {
            impl_->blends[size_t(ni)].set_target(index, blend_in);
        }
    }
    return st->length / (st->rate != 0.0f ? std::fabs(st->rate) : 1.0f);
}

namespace {
int next_dynamic_child(Object* slot, const std::vector<Object*>& children) {
    const int first = get_int(slot, "DynamicStartIndex");
    const int last = get_int(slot, "DynamicEndIndex");
    if (first < 1 || last < first || size_t(last) >= children.size()) return -1;
    const int previous = get_int(slot, "CurrentDynamicAnimIndex");
    return previous >= first && previous < last ? previous + 1 : first;
}
void configured_end_flags(AnimTreeRuntime::Impl* im, Object* slot, bool notify) {
    const int si = node_index(im, slot);
    if (si < 0) return;
    const auto& children = im->children[size_t(si)];
    const int selected = get_int(slot, "CurrentDynamicAnimIndex");
    for (size_t i = 1; i < children.size(); ++i)
        if (seq_state(im, children[i]))
            set_bool(children[i], "bCauseActorAnimEnd", notify && int(i) == selected);
}
}

bool AnimTreeRuntime::play_config_anim(Object* pawn, const Struct& type, const uint8_t* config,
                                       int /*config_type*/) {
    auto field = [&](const char* name) { return type.find_prop(names().make(name)); };
    auto read = [&](const char* name, auto fallback) {
        const Property* p = field(name);
        if (p && p->size() == sizeof fallback) std::memcpy(&fallback, config + p->offset, sizeof fallback);
        return fallback;
    };
    auto flag = [&](const char* name) {
        const Property* p = field(name);
        return p && bool_get(p, config + p->offset);
    };
    const int slot_index = read("BlendNodeIndex", uint8_t{0});
    const ScriptArray* slots = get_array(pawn, "AnimBlendNodes");
    Object* slot = array_object(slots, slot_index);
    Kismet* kismet = impl_->world->kismet();
    const bool tracing = kismet && kismet->trace_enabled();
    if (!slot) {
        if (tracing) kismet->trace_line("f" + std::to_string(impl_->world->frame()) +
            " PlayConfigAnim no configured node at " + std::to_string(slot_index) +
            " count " + std::to_string(slots ? slots->num : 0));
        return true;
    }
    if (!class_is(slot, "AliceGameAnimNode_BlendBySlot_Pawn") || !init_runtime(impl_)) return false;
    const int slot_id = node_index(impl_, slot);
    if (slot_id < 0 || !impl_->has_blend[size_t(slot_id)]) return false;
    const auto& children = impl_->children[size_t(slot_id)];
    World& world = *impl_->world;
    const int child = next_dynamic_child(slot, children);
    if (child < 0) return false;
    Object* sequence = children[size_t(child)];
    AnimSequenceState* st = seq_state(impl_, sequence);
    const uint8_t play_type = read("AnimPlayType", uint8_t{0});
    const ScriptArray choices = read("AnimationNames", ScriptArray{});
    const int choice = play_type == 0 && choices.num > 1
        ? int(core_natives_random_draw() % uint32_t(choices.num)) : 0;
    Name animation;
    if (st) {
        const int sequence_id = node_index(impl_, sequence);
        auto& current = impl_->configured_sequences[size_t(sequence_id)];
        impl_->has_configured_sequence[size_t(sequence_id)] = 1;
        current.slot = slot;
        ++current.playback;
        if (choice < choices.num && choices.data) {
            current.anim_type = read("AnimType", int32_t{0});
            // Animation type is native state on the cooked sequence class.
            set_int(sequence, "AnimType", current.anim_type);
            for (const auto& pair : {std::pair{"RootBoneTransitionOption", "RootBoneOption"},
                                     std::pair{"RootBoneRotationOption", "RootRotationOption"}}) {
                const Property* src = field(pair.first);
                const Property* dst = prop(sequence, pair.second);
                if (src && dst && src->size() == 3 && dst->size() == 3)
                    std::memcpy(sequence->props + dst->offset, config + src->offset, 3);
            }
            std::memcpy(&animation, static_cast<const uint8_t*>(choices.data) + size_t(choice) * sizeof animation,
                        sizeof animation);
            set_anim(sequence, animation);
        }
        const float rate = read("PlayRate", 0.0f);
        play_anim(sequence, flag("bLoop"), rate > kEpsilon ? rate : 1.0f, true, 0.0f, true);
    }
    impl_->slot_sequence[size_t(slot_id)] = st ? sequence : nullptr;
    set_int(slot, "CurrentDynamicAnimIndex", child);
    request_configured_child(impl_, slot_id, child, read("BlendInTime", 0.0f));
    configured_end_flags(impl_, slot, flag("bCauseActorAnimEnd"));
    world.set_byte(slot, "CurrentDynamicAnimPlayType", play_type);
    set_bool(slot, "bIsPlayingCustomAnim", true);
    set_float(slot, "CurrentPendingBlendOutTime", read("BlendOutTime", 0.0f));
    if (tracing) kismet->trace_line("f" + std::to_string(world.frame()) + " PlayConfigAnim " +
        slot->path() + " child " + std::to_string(child) + " clip " + names().str(animation) +
        " length " + std::to_string(st ? st->length : 0.0f) + " rate " +
        std::to_string(sequence ? get_float(sequence, "Rate") : 0.0f) + " config rate " +
        std::to_string(read("PlayRate", 0.0f)));
    return true;
}
Object* AnimTreeRuntime::configured_sequence(Object* slot) const {
    const int slot_id = node_index(impl_, slot);
    if (slot_id < 0) return nullptr;
    const auto& children = impl_->children[size_t(slot_id)];
    const int index = get_int(slot, "CurrentDynamicAnimIndex");
    if (index <= 0 || size_t(index) >= children.size()) return nullptr;
    Object* sequence = children[size_t(index)];
    return seq_state(impl_, sequence) ? sequence : nullptr;
}

bool AnimTreeRuntime::stop_configured_slot(Object* slot, float blend_out, bool force_stop, bool force_end) {
    if (!get_bool(slot, "bIsPlayingCustomAnim")) return true;
    if (!init_runtime(impl_)) return false;
    const int slot_id = node_index(impl_, slot);
    if (slot_id < 0 || !impl_->has_blend[size_t(slot_id)]) return false;
    Object* sequence = configured_sequence(slot);
    if (sequence && force_stop) {
        auto* playback = seq_state(impl_, sequence);
        playback->playing = false;
        set_bool(sequence, "bPlaying", false);
        set_bool(sequence, "bCauseActorAnimEnd", force_end);
        if (force_end) {
            configured_child_ended(impl_, slot_id, node_index(impl_, sequence));
            if (get_bool(sequence, "bCauseActorAnimEnd")) fire_actor_anim_end(impl_, sequence, playback->time, 0.f);
        }
    }
    if (!sequence || !get_bool(sequence, "bCauseActorAnimEnd")) set_bool(slot, "bIsPlayingCustomAnim", false);
    if (double(blend_out) > kConfiguredBlendOutThreshold)
        request_configured_child(impl_, slot_id, 0, blend_out);
    return true;
}

bool AnimTreeRuntime::stop_config_anim(Object* pawn, const ScriptArray* clips, float blend_out,
                                       bool force_stop, bool force_end) {
    const ScriptArray* slots = get_array(pawn, "AnimBlendNodes");
    if (!slots || !slots->num) return true;
    if (!init_runtime(impl_)) return false;
    const int count = clips ? std::min(clips->num, slots->num) : slots->num;
    for (int i = 0; i < count; ++i) {
        Object* slot = array_object(slots, i);
        if (!slot) continue;
        Object* sequence = configured_sequence(slot);
        if (clips) {
            Name name;
            if (!clips->data) break;
            std::memcpy(&name, static_cast<const uint8_t*>(clips->data) + size_t(i) * sizeof name, sizeof name);
            if (name.none() || !sequence || name != get_name(sequence, "AnimSeqName")) continue;
            configured_end_flags(impl_, slot, false);
        }
        if (!stop_configured_slot(slot, blend_out, force_stop, force_end)) return false;
        if (!clips) {
            configured_end_flags(impl_, slot, false);
            sequence = configured_sequence(slot);
        }
        if (impl_->tree_root && sequence) set_name(sequence, "SynchGroupName", {});
    }
    return true;
}

bool AnimTreeRuntime::play_weapon_slot(Object* slot, Name name, float rate, bool loop,
                                       float blend_in, float blend_out) {
    if (!init_runtime(impl_)) return false;
    const int slot_id = node_index(impl_, slot);
    if (slot_id < 0 || !impl_->has_blend[size_t(slot_id)]) return false;
    const int child = next_dynamic_child(slot, impl_->children[size_t(slot_id)]);
    if (child < 0) return false;
    set_int(slot, "CurrentDynamicAnimIndex", child);
    Object* sequence = configured_sequence(slot);
    if (sequence) {
        const int sequence_id = node_index(impl_, sequence);
        auto& current = impl_->configured_sequences[size_t(sequence_id)];
        impl_->has_configured_sequence[size_t(sequence_id)] = 1;
        current.slot = slot;
        ++current.playback;
        set_anim(sequence, name);
        play_anim(sequence, loop, rate > kEpsilon ? rate : 1.f, true, 0.f, true);
    }
    request_configured_child(impl_, slot_id, child, blend_in);
    set_bool(slot, "bIsPlayingCustomAnim", true);
    set_float(slot, "CurrentPendingBlendOutTime", blend_out);
    configured_end_flags(impl_, slot, false);
    return true;
}

bool AnimTreeRuntime::stop_custom_anim(Object* node, float blend_out) {
    if (!init_runtime(impl_)) return false;
    const int ni = node_index(impl_, node);
    if (impl_->is_me()) {
        // UAnimNodeSlot::StopCustomAnim (PC 0x00cf3180): clear bIsPlayingCustomAnim
        // first, then target source (0) with caller blend_out. Preserve CustomChildIndex,
        // PendingBlendOutTime and child clocks.
        if (ni < 0 || !impl_->has_blend[size_t(ni)]) return false;
        if (get_bool(node, "bIsPlayingCustomAnim")) {
            set_bool(node, "bIsPlayingCustomAnim", false);
            me_set_slot_target(impl_, size_t(ni), 0, blend_out);
        }
        return true;
    }
    if (impl_->td_pawn_slots()) {
        if (ni < 0 || node->package || !impl_->has_blend[size_t(ni)]) return false;
        if (get_bool(node, "bIsPlayingCustomAnim"))
            set_td_slot_target(impl_, size_t(ni), 0, blend_out);
        return true;
    }
    Object* seq_node = custom_sequence(node);
    if (seq_node) stop_anim(seq_node);
    if (ni >= 0 && impl_->has_blend[size_t(ni)]) impl_->blends[size_t(ni)].set_target(0, blend_out);
    return true;
}

// UAnimNodeSlot::MAT_SetAnimPosition (0x00cf30f0): the clip of a scene does not play, the scene holds its place.
// TdPlayerPawn (0x012be9a0) also takes the movement and the turn of the root out of every clip of the slot.
void AnimTreeRuntime::scene_clip(Object* slot, int channel, Name clip, float position, bool looping) {
    if (!init_runtime(impl_) || !impl_->is_me()) return;
    const int ni = node_index(impl_, slot);
    if (ni < 0 || channel < 0 || impl_->kinds[size_t(ni)] != Kind::Slot) return;
    const auto& children = impl_->children[size_t(ni)];
    if (size_t(channel) + 1 < children.size()) {
        Object* seq = children[size_t(channel) + 1];
        if (AnimSequenceState* st = seq_state(impl_, seq)) {
            if (get_name(seq, "AnimSeqName") != clip) set_anim(seq, clip);
            st->playing = false;
            st->looping = looping;
            set_bool(seq, "bPlaying", false);
            set_bool(seq, "bLooping", looping);
            set_position(seq, position, false);  // MeMatineeCast::play_events calls the events
        }
    }
    if (!class_is(slot, "TdAnimNodeSlot")) return;
    for (size_t i = 1; i < children.size(); ++i) {
        if (!seq_state(impl_, children[i])) continue;
        for (const char* option : {"RootBoneOption", "RootRotationOption"})
            if (auto* p = prop(children[i], option); p && p->pk == PropKind::Byte && p->size() == 3)
                std::memset(children[i]->props + p->offset, 2, 3);
    }
}

void me_scene_weights(const float* channels, int count, float* weights, int children) {
    if (children == 1) weights[0] = 1.f;
    if (children < 2) return;
    float used = 0.f;
    for (int i = children - 1; i > 0; --i) {
        const float asked = i - 1 < count ? std::min(std::max(channels[i - 1], 0.f), 1.f) : 0.f;
        weights[i] = (1.f - used) * asked;
        used += weights[i];
    }
    weights[0] = 1.f - used;
}

void AnimTreeRuntime::scene_weights(Object* slot, const std::vector<float>& channels) {
    if (!init_runtime(impl_) || !impl_->is_me()) return;
    const int ni = node_index(impl_, slot);
    if (ni < 0 || !impl_->has_blend[size_t(ni)] || impl_->kinds[size_t(ni)] != Kind::Slot) return;
    auto& blend = impl_->blends[size_t(ni)];
    me_scene_weights(channels.data(), int(channels.size()), blend.weight.data(), blend.child_count);
    sync_td_slot_weights(slot, blend, impl_->node_props[size_t(ni)].tick);
}

// UTdPlayerPawn::MAT_FinishAnimControl (0x012beab0): every slot goes back to the tree in 0.1 seconds.
void AnimTreeRuntime::scene_over() {
    if (!init_runtime(impl_) || !impl_->is_me()) return;
    for (size_t i = 0; i < impl_->nodes.size(); ++i)
        if (impl_->kinds[i] == Kind::Slot && impl_->has_blend[i]) me_set_slot_target(impl_, i, 0, .1f);
}

Object* AnimTreeRuntime::custom_sequence(Object* node) const {
    if (impl_->is_me()) {
        const int ni = node_index(impl_, node);
        return ni < 0 ? nullptr : node_object(impl_, me_custom_sequence_index(impl_, size_t(ni)));
    }
    const int ni = node_index(impl_, node);
    return ni >= 0 ? impl_->slot_sequence[size_t(ni)] : nullptr;
}

Name AnimTreeRuntime::played_animation(Object* node) const {
    Object* seq = custom_sequence(node);
    return seq ? get_name(seq, "AnimSeqName") : Name{};
}

namespace {
bool moves_bones(AnimTreeRuntime::Impl* im, Object* control) {
    const auto& all = im->limb_controls;
    const auto& shifts = im->shift_controls;
    const auto& eyes = im->eye_controls;
    const auto& lids = im->lid_controls;
    const auto& feet = im->foot_controls;
    if (control && (control == im->head_pitch || control == im->head_yaw)) return true;
    if (std::any_of(feet.begin(), feet.end(), [&](const auto& c) { return c.object == control; })) return true;
    return std::any_of(all.begin(), all.end(), [&](const auto& c) { return c.object == control; }) ||
           std::any_of(eyes.begin(), eyes.end(), [&](const auto& c) { return c.object == control; }) ||
           std::any_of(lids.begin(), lids.end(), [&](const auto& c) { return c.object == control; }) ||
           std::any_of(shifts.begin(), shifts.end(), [&](const auto& c) { return c.object == control; });
}
}  // namespace

bool AnimTreeRuntime::set_control_active(Object* control, bool active) {
    if (!init_runtime(impl_)) return false;
    if (moves_bones(impl_, control)) {  // 00D0FCA0
        const float time = std::max(0.f, get_float(control, active ? "BlendInTime" : "BlendOutTime"));
        set_float(control, "StrengthTarget", active ? 1.f : 0.f);
        set_float(control, "BlendTimeToGo", time);
        if (!time) set_float(control, "ControlStrength", active ? 1.f : 0.f);
        return true;
    }
    const int ni = node_index(impl_, control);
    if (ni >= 0) impl_->control_active[size_t(ni)] = active ? 1 : 0;
    set_bool(control, "bSetStrengthFromAnimNode", active);
    return true;
}

bool AnimTreeRuntime::set_control_strength(Object* control, float strength, float blend_time) {
    if (!init_runtime(impl_)) return false;
    strength = std::max(0.0f, std::min(1.0f, strength));
    const auto& turns = impl_->turn_controls;
    if (control && (control == impl_->swing || control == impl_->swing_root || moves_bones(impl_, control) ||
                    std::any_of(turns.begin(), turns.end(), [&](const auto& c) { return c.object == control; }))) {
        me_set_control_strength(*impl_->world, control, strength, blend_time);
        return true;
    }
    const int ni = node_index(impl_, control);
    if (ni >= 0) impl_->control_strength[size_t(ni)] = strength;
    set_float(control, "ControlStrength", strength);
    set_float(control, "StrengthTarget", strength);
    set_float(control, "BlendTimeToGo", blend_time);
    return true;
}

void AnimTreeRuntime::aim_head(const HeadAim& aim) { impl_->head_aim = aim; }
const HeadAim& AnimTreeRuntime::head_aim() const { return impl_->head_aim; }

int AnimTreeRuntime::head_chest() {
    return init_runtime(impl_) && impl_->head_pitch && impl_->head_yaw ? impl_->head_chest : -1;
}

bool AnimTreeRuntime::render_bones(std::vector<BoneXform>* out, bool in_place) {
    if (!init_runtime(impl_)) return false;
    if (!pose_whole(impl_)) build_pose(impl_);
    return compose_component_bones(impl_, out, in_place);
}

bool AnimTreeRuntime::live_render_bones(std::vector<BoneXform>* out, bool in_place) const {
    if (!impl_->init_ok) return false;
    if (impl_->planned) build_pose(impl_);
    return compose_component_bones(impl_, out, in_place);
}

const PosePlan* AnimTreeRuntime::drawn_plan(bool live) {
    if (live ? !impl_->init_ok : !init_runtime(impl_)) return nullptr;
    if (!live) take_pose(impl_);
    return impl_->planned ? &impl_->plan : nullptr;
}

bool AnimTreeRuntime::some_component_bones(const BoneSet& bones, std::vector<BoneXform>* out) {
    const auto& mesh = impl_->mesh_entry->mesh;
    BoneSet all;
    bones.each([&](size_t b) { add_chain(mesh, b, all); });
    const auto* local = local_bones(impl_, all);
    if (!local) return false;
    out->resize(mesh.bones.size());
    all.each([&](size_t b) {
        const int parent = mesh.bones[b].parent;
        (*out)[b] = parent >= 0 && size_t(parent) < b ? xform_mul((*out)[size_t(parent)], local[b]) : local[b];
    });
    return true;
}

bool AnimTreeRuntime::component_bones(std::vector<BoneXform>* out) {
    if (!init_runtime(impl_)) return false;
    if (impl_->pose_pending) build_pose(impl_);
    return compose_component_bones(impl_, out);
}

bool AnimTreeRuntime::find_bone_index(Name bone_name, int* index) const {
    if (!init_runtime(impl_)) {
        if (!impl_->mesh_entry || !impl_->mesh_entry->ok || impl_->tree_root) return false;
    }
    if (!impl_->mesh_entry || !impl_->mesh_entry->ok) return false;
    if (head_focus_bind_slow) return find_bone(impl_->mesh_entry->mesh, bone_name, index);
    auto& asked = impl_->asked_bones;
    auto known = std::find_if(asked.begin(), asked.end(), [&](const auto& bone) { return bone.first == bone_name; });
    if (known == asked.end()) {
        int found = -1;
        if (!find_bone(impl_->mesh_entry->mesh, bone_name, &found)) found = -1;
        known = asked.insert(asked.end(), {bone_name, found});
    }
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_CHECK_FIELD_ROWS") != nullptr;
    int again = -1;
    if (check && (find_bone(impl_->mesh_entry->mesh, bone_name, &again) ? again : -1) != known->second)
        throw std::logic_error("another bone for " + names().str(bone_name));
#endif
    if (known->second < 0) return false;
    *index = known->second;
    return true;
}

// USkeletalMeshComponent::GetBoneMatrix (PC 0x00d19c70): supports ParentAnimComponent
// + ParentBoneMap remap, multiplies by THIS component's LocalToWorld, returns identity
// on invalid index or missing pose.
Mat4 AnimTreeRuntime::bone_matrix(int32_t index) {
    Mat4 result;
    BoneMatrices matrices;
    // One bone needs its own ancestors only, like the bodies of a physics query.
    if (index < 0 || !bone_matrices(matrices, !pose_chain_slow)) return result;
    matrices.get(index, result);
#if ME_HOST_CHECKS
    // ME_CHECK_BONES=1: the same bone from the whole pose, byte by byte.
    static struct Audit {
        bool on = std::getenv("ME_CHECK_BONES") != nullptr;
        unsigned long long bones = 0;
        ~Audit() {
            if (on) std::fprintf(stderr, "ME_CHECK_BONES bones=%llu differences=0\n", bones);
        }
    } audit;
    if (audit.on) {
        Mat4 whole;
        BoneMatrices full;
        if (bone_matrices(full)) full.get(index, whole);
        if (std::memcmp(whole.m, result.m, sizeof whole.m)) {
            std::fprintf(stderr, "ME_CHECK_BONES another place for bone %d\n", index);
            std::abort();
        }
        ++audit.bones;
    }
#endif
    return result;
}

bool AnimTreeRuntime::BoneMatrices::get(int32_t index, Mat4& result) const {
    if (!pose || index < 0) return false;
    if (remap) {
        if (!remap->data || index >= remap->num) return false;
        std::memcpy(&index, static_cast<const uint8_t*>(remap->data) + size_t(index) * sizeof(index),
                    sizeof index);
    }
    if (size_t(index) >= pose->size()) return false;
    if (skeleton && !ready[size_t(index)]) {
        BoneSet wanted;
        if (source->planned) add_chain(*skeleton, size_t(index), wanted);
        const BoneXform* local = local_bones(source, wanted);
        if (!local) return false;
        // Follow precisely the full pose's parent cutoff. Each step strictly
        // decreases the index, so a chain fits in the same bound as ready.
        uint8_t chain[256];
        size_t count = 0, i = size_t(index);
        while (!ready[i]) {
            const int parent = skeleton->bones[i].parent;
            if (parent < 0 || size_t(parent) >= i) {
                (*pose)[i] = local[i];
                ready.set(i);
                break;
            }
            chain[count++] = uint8_t(i);
            i = size_t(parent);
        }
        while (count) {
            const auto child = chain[--count];
            (*pose)[child] = xform_mul((*pose)[i], local[child]);
            ready.set(child);
            i = child;
        }
    }
    result = mat4_mul(local_to_world, mat4_from_xform((*pose)[size_t(index)]));
    return true;
}

void AnimTreeRuntime::BoneMatrices::prepare(const int* bones, size_t count) const {
    if (!skeleton || remap || !source->planned) return;
    BoneSet wanted;
    for (size_t i = 0; i < count; ++i)
        if (size_t(bones[i]) < skeleton->bones.size()) add_chain(*skeleton, size_t(bones[i]), wanted);
    local_bones(source, wanted);
}

namespace {

// Can the bodies of this mesh be bounded without its whole pose? A plan has the
// place of the hub, controls included. Then only the masks matter (`hub`).
bool pose_bounded(const AnimTreeRuntime::Impl* im, Object* actor, Object* mesh, bool hub = false) {
    const bool known = !im->pose_pending || (hub && im->planned);
    if (!im->init_ok || im->owner != actor || im->mesh_object != mesh || im->ragdoll ||
        // A sampled pose holds its controls and locks already. Only the bound
        // of a pose that still waits depends on the rig.
        ((!known || skel_bots_only) && (!im->td_bot || im->swing)) || (im->pose_pending && !im->convex_masks) ||
        get_object(im->component, "ParentAnimComponent") ||
        im->world->skeletal_attachment(im->component).parent) return false;
    const auto& skeleton = im->mesh_entry->mesh;
    const auto& bones = skeleton.bones;
    if (bones.empty() || bones.size() > 256) return false;
    return im->pose_pending || pose_whole(im);
}

// The place of an unattached component. Read each transform once, preserving
// the per-axis float order.
Mat4 component_matrix(World& w, Object* component, Object* owner, Quat basis, Vec3 origin) {
    Mat4 result;
    const auto axes = w.get_vec(component, "Scale3D");
    const auto scale = w.get_float(component, "Scale");
    const auto rotation = quat_from_rot(w.get_rot(component, "Rotation"));
    const auto draw = w.get_vec(owner, "DrawScale3D");
    const auto factor = w.get_float(owner, "DrawScale");
    const auto body = quat_from_rot(w.get_rot(owner, "Rotation"));
    const Vec3 columns[] = {{1,0,0}, {0,1,0}, {0,0,1}, origin};
    for (int i = 0; i < 4; ++i) {
        auto v = quat_rotate(basis, columns[i]);
        v = quat_rotate(rotation, {v.x*axes.x*scale, v.y*axes.y*scale, v.z*axes.z*scale});
        if (i == 3) {
            const auto t = w.get_vec(component, "Translation");
            const auto p = w.get_vec(owner, "PrePivot");
            v = {v.x+t.x-p.x, v.y+t.y-p.y, v.z+t.z-p.z};
        }
        v = quat_rotate(body, {v.x*draw.x*factor, v.y*draw.y*factor, v.z*draw.z*factor});
        if (i == 3) {
            const auto at = w.get_vec(owner, "Location");
            v = {v.x+at.x, v.y+at.y, v.z+at.z};
        }
        std::memcpy(result.m + i*4, &v, sizeof v);
    }
    return result;
}

}  // namespace

float AnimTreeRuntime::trace_reach(Object* actor, Object* mesh) {
    auto* im = impl_;
    if (!pose_bounded(im, actor, mesh)) return -1.f;
    const auto& skeleton = im->mesh_entry->mesh;
    const auto& bones = skeleton.bones;
    auto& radius = im->pose_pending ? im->bind_reach : im->sampled_reach;
    if (radius < 0.f) {
        float chain[256];
        float longest = 0.f;
        for (size_t i = 0; i < bones.size(); ++i) {
            const auto parent = size_t(bones[i].parent);
            float length = bone_length(im->pose_pending ? im->reference(i).pos : im->local_pose[i].pos);
            // Clip excursions use the mesh bind length. The character
            // may also have an alternate reference selected by the head.
            if (im->pose_pending && im->alternate_reference)
                length = std::max(length, bone_length(bones[i].ref.pos));
            if (!std::isfinite(length)) return -1.f;
            chain[i] = length + (parent < i ? chain[parent] : 0.f);
            longest = std::max(longest, chain[i]);
        }
        radius = longest + bone_length(skeleton.mesh_origin);
    }
    if (!im->pose_pending) return radius;
    if (im->planned) {
        float distance = radius;
        for (const auto& step : im->plan.steps) {
            if (step.what == PosePlan::Do::Clip)
                distance += clip_stretch(*im->plan.clips[size_t(step.index)].clip, skeleton, im->plan.discard_root) +
                            weapon_stretch(im->plan.clips[size_t(step.index)].offset);
            if (step.what == PosePlan::Do::Aim) distance += im->plan.aims[size_t(step.index)].stretch;
        }
        return distance;
    }
    PoseReach reach{radius, cached_bool(im, im->component, "bForceDiscardRootMotion")};
    if (im->tree_root) reach_once(im, im->root_index, reach);
    return reach.distance;
}

void AnimTreeRuntime::Bodies::bind(const SkelMesh& mesh) {
    static uint32_t last = 0;
    id = ++last;
    hub = -1;
    const auto& bones = mesh.bones;
    limb.assign(bones.size(), 0);
    if (list.empty() || bones.size() > 256) return;
    std::vector<uint16_t> below(bones.size());
    for (const auto& body : list)
        for (int b = body.bone;; b = bones[size_t(b)].parent) {
            ++below[size_t(b)];
            if (bones[size_t(b)].parent < 0 || bones[size_t(b)].parent >= b) break;
        }
    for (size_t b = 0; b < bones.size(); ++b) {
        if (below[b] == list.size()) hub = int(b);
        else limb[b] = below[b] != 0;
    }
    // Root motion and the leg correction move these two in ways that only the
    // pose knows. They must be above the limbs.
    for (int b : {0, 1, mesh.root_motion_bone})
        if (b >= 0 && size_t(b) < limb.size() && limb[size_t(b)]) hub = -1;
}

bool AnimTreeRuntime::body_ball(Object* actor, Object* mesh, const Bodies& bodies, float scale, bool known,
                                Vec3* centre, float* radius) {
    auto* im = impl_;
    if (bodies.hub < 0 || (known && im->ball_bodies != bodies.id) || !pose_bounded(im, actor, mesh, true)) return false;
    const auto& skeleton = im->mesh_entry->mesh;
    const auto& bones = skeleton.bones;
    if (im->ball_bodies != bodies.id) {
        if (bodies.limb.size() != bones.size()) return false;
        if (im->pose_pending && !im->planned && !plan_pose(im, false)) return false;
        BoneXform hub;
        if (!compose_component_bone(im, size_t(bodies.hub), &hub)) return false;
        const bool waits = im->planned;
        float chain[256]{};
        for (size_t i = 0; i < bones.size(); ++i) {
            if (!bodies.limb[i]) continue;
            float length = bone_length(waits ? im->reference(i).pos : im->local_pose[i].pos);
            if (waits && im->alternate_reference) length = std::max(length, bone_length(bones[i].ref.pos));
            chain[i] = length + chain[bones[i].parent];
        }
        float reach = 0.f;
        for (const auto& body : bodies.list) reach = std::max(reach, chain[body.bone] + body.reach);
        if (waits) for (const auto& step : im->plan.steps) {
            if (step.what == PosePlan::Do::Clip)
                reach += limb_stretch(*im->plan.clips[size_t(step.index)].clip, skeleton, bodies) +
                         weapon_stretch(im->plan.clips[size_t(step.index)].offset);
            if (step.what == PosePlan::Do::Aim) reach += im->plan.aims[size_t(step.index)].stretch;
        }
        if (!std::isfinite(reach)) return false;
        im->ball_centre = hub.pos;
        im->ball_reach = reach;
        im->ball_bodies = bodies.id;
    }
    const auto place = component_matrix(*im->world, im->component, im->owner,
        quat_from_rot({skeleton.rot_origin[0], skeleton.rot_origin[1], skeleton.rot_origin[2]}), skeleton.mesh_origin);
    *centre = mat4_point(place, im->ball_centre);
    *radius = scale * im->ball_reach;
    return true;
}

bool AnimTreeRuntime::bone_matrices(BoneMatrices& out, bool sparse, bool still) {
    out = {};
    if (!impl_->component) return false;
    AnimTreeRuntime* source = this;
    if (Object* parent = get_object(impl_->component, "ParentAnimComponent")) {
        out.remap = get_array(impl_->component, "ParentBoneMap");
        if (!out.remap || !out.remap->data) return false;
        source = animtree_runtime(*impl_->world, parent);
    }
    if (!source) return false;
    sparse = sparse && source == this && !impl_->world->skeletal_attachment(impl_->component).parent;
    auto* from = source->impl_;
    if (!init_runtime(from)) {
        if (!still || !from->mesh_entry || !from->mesh_entry->ok || from->tree_root) return false;
        take_pose(from);
    }
    if (from->pose_pending) take_pose(from);
    const auto& skeleton = from->mesh_entry->mesh;
    if (!pose_whole(from) && !from->planned) return false;
    if ((sparse || !pose_chain_slow) && skeleton.bones.size() <= out.ready.size()) {
        impl_->query_pose.resize(skeleton.bones.size());
        out.skeleton = &skeleton;
        out.source = from;
    } else {
        if (from->planned) build_pose(from);
        if (!compose_component_bones(from, &impl_->query_pose)) return false;
    }
    if (!impl_->mesh_entry || !impl_->mesh_entry->ok) {
        if (Object* m = get_object(impl_->component, "SkeletalMesh")) bind_skeleton(impl_, m);
    }
    if (!impl_->owner) impl_->owner = find_owner(*impl_->world, impl_->component);
    Object* owner = impl_->owner ? impl_->owner : impl_->component->outer;
    const Vec3 origin = impl_->mesh_entry && impl_->mesh_entry->ok ? impl_->mesh_entry->mesh.mesh_origin
                                                                   : Vec3{0, 0, 0};
    const Rot3 rot_origin = impl_->mesh_entry && impl_->mesh_entry->ok
                                ? Rot3{impl_->mesh_entry->mesh.rot_origin[0],
                                       impl_->mesh_entry->mesh.rot_origin[1],
                                       impl_->mesh_entry->mesh.rot_origin[2]}
                                : Rot3{0, 0, 0};
    const Quat basis = quat_from_rot(rot_origin);
    Mat4 local_to_world;
    if (owner && sparse) {
        // No socket callback between columns.
        local_to_world = component_matrix(*impl_->world, impl_->component, owner, basis, origin);
    } else if (owner) {
        Vec3 columns[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, origin};
        for (int i = 0; i < 4; ++i) {
            Vec3 v = quat_rotate(basis, columns[i]);
            if (!animtree_component_to_world(*impl_->world, impl_->component, owner, &v, i != 3))
                return false;
            local_to_world.m[i * 4] = v.x;
            local_to_world.m[i * 4 + 1] = v.y;
            local_to_world.m[i * 4 + 2] = v.z;
        }
    } else {
        // Standalone component without an owning actor: apply component transform directly.
        Vec3 columns[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, origin};
        const Quat comp_q = quat_from_rot(impl_->world->get_rot(impl_->component, "Rotation"));
        const Vec3 comp_t = impl_->world->get_vec(impl_->component, "Translation");
        const float comp_s = get_float(impl_->component, "Scale", 1.f);
        const Vec3 comp_s3 = get_vec(impl_->component, "Scale3D");
        const Vec3 sc{comp_s3.x != 0.f ? comp_s3.x * comp_s : comp_s,
                      comp_s3.y != 0.f ? comp_s3.y * comp_s : comp_s,
                      comp_s3.z != 0.f ? comp_s3.z * comp_s : comp_s};
        for (int i = 0; i < 4; ++i) {
            Vec3 v = quat_rotate(basis, columns[i]);
            v = quat_rotate(comp_q, {v.x * sc.x, v.y * sc.y, v.z * sc.z});
            if (i == 3) v = {v.x + comp_t.x, v.y + comp_t.y, v.z + comp_t.z};
            local_to_world.m[i * 4] = v.x;
            local_to_world.m[i * 4 + 1] = v.y;
            local_to_world.m[i * 4 + 2] = v.z;
        }
    }
    out.local_to_world = local_to_world;
    out.pose = &impl_->query_pose;
    out.mesh = impl_->mesh_entry && impl_->mesh_entry->ok ? &impl_->mesh_entry->mesh : nullptr;
    return true;
}

bool AnimTreeRuntime::bone_transform(Name bone_name, int space, Vec3* location,
                                     Quat* rotation) const {
    if (!init_runtime(impl_)) {
        if (!impl_->mesh_entry || !impl_->mesh_entry->ok || impl_->tree_root) return false;
        if (!impl_->owner) impl_->owner = find_owner(*impl_->world, impl_->component);
    }
    int index = -1;
    const bool found = find_bone(impl_->mesh_entry->mesh, bone_name, &index);
    BoneXform x;
    take_pose(impl_);
    if (!found) return false;
    if (space >= 2) {
        BoneSet wanted;
        if (impl_->planned) wanted.set(size_t(index));
        const BoneXform* pose = local_bones(impl_, wanted);
        if (!pose) return false;
        x = pose[size_t(index)];
    } else if (!compose_component_bone(impl_, size_t(index), &x)) {
        return false;
    }
    if (space == 0 && impl_->world->linker().profile() == GameProfile::MirrorsEdge) {
        // SpaceBases are in the PC mesh frame (-Y up), before the import
        // transform, component translation and owning actor transform.
        auto& w = *impl_->world;
        auto* component = impl_->component;
        auto* owner = impl_->owner;
        if (!owner) return false;
        const auto& mesh = impl_->mesh_entry->mesh;
        const auto& o = mesh.mesh_origin;
        const auto* r = mesh.rot_origin;
        const Quat basis = quat_from_rot({r[0], r[1], r[2]});
        x.pos = quat_rotate(basis, {x.pos.x + o.x, x.pos.y + o.y, x.pos.z + o.z});
        if (!animtree_component_to_world(w, component, owner, &x.pos, false)) return false;
        if (rotation) {
            const Quat actor = quat_from_rot(w.get_rot(owner, "Rotation"));
            const Quat local = quat_from_rot(w.get_rot(component, "Rotation"));
            x.rot = quat_mul(quat_mul(actor, local), quat_mul(basis, x.rot));
        }
    } else if (space == 0 && impl_->owner) {
        BoneXform actor;
        actor.pos = get_vec(impl_->owner, "Location");
        Rot3 r = Rot3{0, 0, 0};
        Property* p = prop(impl_->owner, "Rotation");
        if (p && p->pk == PropKind::Struct && impl_->owner->props)
            std::memcpy(&r, impl_->owner->props + p->offset, sizeof r);
        actor.rot = quat_from_rot(r);
        x = xform_mul(actor, x);
    }
    if (location) *location = x.pos;
    if (rotation) *rotation = x.rot;
    return true;
}

bool AnimTreeRuntime::socket_transform(Name socket_name, int space, Vec3* location,
                                       Rot3* rotation, Quat* orientation, float* uniform_scale) const {
    return socket_transform(socket_name, space, location, rotation, orientation, uniform_scale, 0);
}

bool AnimTreeRuntime::render_socket_transform(Name socket_name, BoneXform* transform, Vec3* scale,
                                             bool in_place) const {
    if (!impl_->init_ok || socket_name.none()) return false;
    ScriptArray* sockets = get_array(impl_->mesh_object, "Sockets");
    if (!sockets) return false;
    for (int32_t i = 0; i < sockets->num; ++i) {
        Object* socket = array_object(sockets, i);
        if (!socket || get_name(socket, "SocketName") != socket_name) continue;
        int index = -1;
        BoneXform bone;
        if (!find_bone(impl_->mesh_entry->mesh, get_name(socket, "BoneName"), &index)) return false;
        if (in_place ? !compose_component_bone<true>(impl_, size_t(index), &bone)
                     : !compose_component_bone(impl_, size_t(index), &bone)) return false;
        const BoneXform relative{quat_from_rot(impl_->world->get_rot(socket, "RelativeRotation")),
                                 get_vec(socket, "RelativeLocation")};
        *transform = xform_mul(bone, relative);
        *scale = get_vec(socket, "RelativeScale");
        return true;
    }
    return false;
}

bool AnimTreeRuntime::socket_transform(Name socket_name, int space, Vec3* location,
                                       Rot3* rotation, Quat* orientation, float* uniform_scale,
                                       unsigned attachment_depth) const {
    if (attachment_depth >= 16) return false;
    if (!init_runtime(impl_)) return false;
    Object* mesh_object = impl_->mesh_object;
    ScriptArray* arr = get_array(mesh_object, "Sockets");
    if (!arr) return false;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* socket = array_object(arr, i);
        if (!socket || get_name(socket, "SocketName") != socket_name) continue;
        int index = -1;
        if (!find_bone(impl_->mesh_entry->mesh, get_name(socket, "BoneName"), &index)) return false;
        take_pose(impl_);
        BoneXform bone;
        if (!compose_component_bone(impl_, size_t(index), &bone)) return false;
        BoneXform rel;
        rel.pos = get_vec(socket, "RelativeLocation");
        rel.rot = quat_from_rot(impl_->world->get_rot(socket, "RelativeRotation"));
        BoneXform x = xform_mul(bone, rel);
        float inherited_scale = 1.f;
        auto& world = *impl_->world;
        const auto attachment = world.skeletal_attachment(impl_->component);
        if (space == 0 && attachment.parent && !attachment.socket.none()) {
            auto* parent_runtime = animtree_runtime(world, attachment.parent);
            BoneXform parent;
            float anchor_scale = 1.f;
            if (!parent_runtime ||
                !parent_runtime->socket_transform(attachment.socket, 0, &parent.pos, nullptr,
                                                  &parent.rot, &anchor_scale, attachment_depth + 1))
                return false;
            if (world.get_bool(impl_->component, "AbsoluteTranslation")) parent.pos = {};
            if (world.get_bool(impl_->component, "AbsoluteRotation")) parent.rot = {};
            if (world.get_bool(impl_->component, "AbsoluteScale")) anchor_scale = 1.f;
            const auto scale = world.get_vec(impl_->component, "Scale3D");
            const float scalar = world.get_float(impl_->component, "Scale");
            const Vec3 component_scale{scale.x * scalar, scale.y * scalar, scale.z * scalar};
            x.pos = {x.pos.x * component_scale.x, x.pos.y * component_scale.y,
                     x.pos.z * component_scale.z};
            BoneXform component;
            component.pos = world.get_vec(impl_->component, "Translation");
            component.rot = quat_from_rot(world.get_rot(impl_->component, "Rotation"));
            x = xform_mul(component, x);
            x.pos = {x.pos.x * anchor_scale, x.pos.y * anchor_scale, x.pos.z * anchor_scale};
            x = xform_mul(parent, x);
            if (uniform_scale && (component_scale.x != component_scale.y ||
                                  component_scale.x != component_scale.z))
                return false;
            inherited_scale = anchor_scale * component_scale.x;
        } else
        if (space == 0 && impl_->owner) {
            BoneXform actor;
            actor.pos = get_vec(impl_->owner, "Location");
            Rot3 r{0, 0, 0};
            Property* p = prop(impl_->owner, "Rotation");
            if (p && p->pk == PropKind::Struct && impl_->owner->props)
                std::memcpy(&r, impl_->owner->props + p->offset, sizeof r);
            actor.rot = quat_from_rot(r);
            x = xform_mul(actor, x);
        }
        if (uniform_scale) {
            const Vec3 scale = get_vec(socket, "RelativeScale");
            if (scale.x != scale.y || scale.x != scale.z) return false;
            *uniform_scale = inherited_scale * scale.x;
        }
        if (orientation) *orientation = x.rot;
        if (location) *location = x.pos;
        if (rotation) *rotation = rot_from_quat(x.rot);
        return true;
    }
    return false;
}

bool AnimTreeRuntime::skinned_vertices(std::vector<SkelVertex>* out, Vec3* bounds_min,
                                       Vec3* bounds_max) {
    if (!init_runtime(impl_)) return false;
    if (!pose_whole(impl_)) build_pose(impl_);
    return skin_pose(impl_, out, bounds_min, bounds_max);
}

// --- registry and world hook ------------------------------------------------
AnimTreeRuntime* animtree_runtime(World& world, Object* component) {
    if (!component) return nullptr;
    auto it = world.animtree_runtimes_.find(component);
    if (it != world.animtree_runtimes_.end()) return it->second.get();
    auto p = std::unique_ptr<AnimTreeRuntime>(new AnimTreeRuntime(world, component));
    AnimTreeRuntime* raw = p.get();
    world.animtree_runtimes_.emplace(component, std::move(p));
    return raw;
}

AnimTreeRuntime* animtree_runtime_for_object(World& world, Object* object) {
    if (!object) return nullptr;
    if (is_component_object(object)) return animtree_runtime(world, object);
    if (Object* comp = get_object(object, "SkelComponent")) return animtree_runtime(world, comp);
    // Shared templates may leave several matches without SkelComponent.
    Object* chosen = nullptr;
    for (const auto& kv : world.animtree_runtimes_) {
        for (Object* n : kv.second->nodes())
            if (n == object && (!chosen || world.vm().object_order(kv.first) < world.vm().object_order(chosen)))
                chosen = kv.first;
    }
    if (chosen) return world.animtree_runtimes_.at(chosen).get();
    if (class_is(object, "Engine.Pawn"))
        if (Object* mesh = get_object(object, "Mesh")) return animtree_runtime(world, mesh);
    return nullptr;
}

namespace {
const SocketSkeleton* particle_socket_skeleton(Linker& lk, Object* mesh) {
    auto& anim = cache(lk);
    auto [it, added] = anim.socket_skeletons.try_emplace(mesh);
    auto& result = it->second;
    if (!added) return &result;

    SkelMesh skeleton;
    const auto full = anim.meshes.find(mesh);
    const SkelMesh* source = nullptr;
    if (full != anim.meshes.end() && full->second.ok) source = &full->second.mesh;
    else if (anim.lk && mesh->package && mesh->package->released()) {
        // Only the retained cooked bytes remain, and a full read consumes them. The skeleton stands at
        // their start; else decode the mesh once into the shared cache.
        MeshEntry* entry = nullptr;
        if (!mesh_frame_slow && load_skeletal_bind_pose(*anim.lk,mesh,&skeleton,nullptr)) source = &skeleton;
        else if (ensure_mesh(anim,mesh,&entry)) source = &entry->mesh;
    }
    else if (anim.lk && load_skeletal_bind_pose(*anim.lk,mesh,&skeleton,nullptr)) source = &skeleton;
    if (!source) return &result;

    result.origin = source->mesh_origin;
    result.rotation = {source->rot_origin[0], source->rot_origin[1], source->rot_origin[2]};
    skel_bind_world(*source,&result.bind_pose);
    for (size_t i = 0; i < source->bones.size(); ++i)
        result.bones.emplace(source->bones[i].name,i);

    const auto sockets = apt::property(mesh,"Sockets");
    for (int i = 0; i < sockets.array().num; ++i) {
        const auto item = sockets.element(i);
        const auto* object = item.object();
        auto field = [&](const char* key) { return object ? apt::property(object,key) : item.field(key); };
        const Name name = field("SocketName").as<Name>(PropKind::Name);
        if (name.none()) continue;
        const auto bone = result.bones.find(names().str(field("BoneName").as<Name>(PropKind::Name)));
        if (bone == result.bones.end()) continue;
        const BoneXform relative{quat_from_rot(field("RelativeRotation").as<Rot3>(PropKind::Struct)),
                                 field("RelativeLocation").as<Vec3>(PropKind::Struct)};
        result.sockets.emplace(std::pair{name.index,name.number},SocketSkeleton::Socket{bone->second,relative});
    }
    return &result;
}
} // namespace

void animtree_decode_ahead(Linker& lk, const std::vector<Object*>& assets, bool soon) {
    auto& c = cache(lk);
    const bool meshes = tree_reads_whole_mesh(c);  // a skeleton is there at once
    for (auto* asset : assets) {
        if (!meshes && apt::is_a(asset, "SkeletalMesh")) continue;
        const auto clip = c.sequences.find(asset);
        const auto mesh = c.meshes.find(asset);
        if ((clip != c.sequences.end() && clip->second.attempted) || (mesh != c.meshes.end() && mesh->second.attempted))
            continue;
        c.ahead.ask(asset, soon);
    }
}

bool animtree_decoded_ahead(Linker& lk, bool wait) { return cache(lk).ahead.settled(wait); }

AheadWork animtree_ahead_work(const Linker& lk) {
    const auto* c = find_cache(lk);
    return c ? c->ahead.work() : AheadWork{};
}

const AnimSequence* animtree_cached_sequence(Linker& lk, Object* clip, std::string& error) {
    auto& entry = decode_sequence(cache(lk), clip);
    if (entry.ok) return &entry.seq;
    error = entry.error;
    return nullptr;
}

Object* animtree_loaded_mesh(const Linker& lk, Object* mesh) {
    if (!mesh || !mesh->synthesized) return mesh;
    auto* found = lk.find(mesh->path(), "SkeletalMesh");
    return found && found->package && found->export_index >= 0 ? found : mesh;
}

const SkelMesh* animtree_cached_mesh(Linker& lk, Object* mesh) {
    MeshEntry* entry = nullptr;
    if (!apt::is_a(mesh, "SkeletalMesh") || !ensure_mesh(cache(lk), mesh, &entry)) return nullptr;
    return &entry->mesh;
}

const SkelMesh* animtree_kept_mesh(Linker& lk, Object* mesh) {
    if (!mesh) return nullptr;
    const auto* package = mesh->package;
    if (package && package->released() && !cache(lk).meshes.count(mesh) &&
        (mesh->export_index < 0 || !package->retained_native_export_bytes(size_t(mesh->export_index)))) return nullptr;
    return animtree_cached_mesh(lk, mesh);
}

void animtree_keep_mesh_box(Linker& lk, Object* mesh) {
    auto& boxes = cache(lk).mesh_boxes;
    if (!apt::is_a(mesh, "SkeletalMesh") || boxes.count(mesh)) return;
    SkelMesh skeleton;
    // A tree has used up the kept bytes of its mesh, so the box then comes from the mesh of the tree.
    if (animtree_bind_pose(lk, mesh, &skeleton, nullptr)) boxes[mesh] = {skeleton.bounds_origin, skeleton.bounds_extent};
}

const MeshBox* animtree_mesh_box(const Linker& lk, Object* mesh) {
    const auto* c = find_cache(lk);
    if (!c) return nullptr;
    const auto it = c->mesh_boxes.find(mesh);
    return it != c->mesh_boxes.end() ? &it->second : nullptr;
}

bool animtree_bind_pose(Linker& lk, Object* mesh, SkelMesh* out, std::string* error) {
    const auto& known = cache(lk).meshes;
    const auto it = known.find(mesh);
    if (it == known.end() || !it->second.ok) return load_skeletal_bind_pose(lk, mesh, out, error);
    const auto& whole = it->second.mesh;
    *out = {};
    out->name = whole.name;
    out->bones = whole.bones;
    out->materials = whole.materials;
    out->mesh_origin = whole.mesh_origin;
    std::copy(std::begin(whole.rot_origin), std::end(whole.rot_origin), out->rot_origin);
    out->root_motion_bone = whole.root_motion_bone;
    out->bounds_origin = whole.bounds_origin;
    out->bounds_extent = whole.bounds_extent;
    out->bounds_radius = whole.bounds_radius;
    out->skeletal_depth = whole.skeletal_depth;
    out->ok = true;
    if (error) error->clear();
    return true;
}

bool animtree_mesh_import(Linker& lk, Object* mesh, Vec3* origin, Rot3* rotation) {
    if (!apt::is_a(mesh, "SkeletalMesh")) return false;
    const auto& skeleton = *particle_socket_skeleton(lk, mesh);
    if (skeleton.bind_pose.empty()) return false;
    *origin = skeleton.origin;
    *rotation = skeleton.rotation;
    return true;
}

void animtree_preload_particle_sockets(Linker& lk, const std::vector<Object*>& objects) {
    for (auto* object : objects) {
        // Script can later attach to any named socket or directly to a bone.
        if (apt::is_a(object,"SkeletalMesh")) particle_socket_skeleton(lk,object);
    }
}

bool animtree_has_bone(World& world, const Object* component, Name bone) {
    auto* mesh = apt::property(component,"SkeletalMesh").object();
    if (!mesh || bone.none()) return false;
    const auto& bones = particle_socket_skeleton(world.linker(), mesh)->bones;
    return bones.find(names().str(bone)) != bones.end();
}

bool animtree_visual_socket(World& world, const Object* component, Name socket, Vec3* location,
                            Rot3* rotation) {
    auto* mesh = apt::property(component,"SkeletalMesh").object();
    if (!mesh) return false;
    const auto& skeleton = *particle_socket_skeleton(world.linker(), mesh);
    auto found = skeleton.sockets.find({socket.index,socket.number});
    size_t index = 0;
    BoneXform relative;
    if (found != skeleton.sockets.end()) {
        index = found->second.bone;
        relative = found->second.relative;
    } else {
        const auto bone = skeleton.bones.find(names().str(socket));
        if (bone == skeleton.bones.end()) return false;
        index = bone->second;
    }

    const auto* pose = &skeleton.bind_pose;
    const auto it = world.animtree_runtimes_.find(const_cast<Object*>(component));
    if (it != world.animtree_runtimes_.end()) {
        auto* runtime = it->second->impl();
        if (runtime->init_ok && runtime->mesh_object == mesh) {
            if (runtime->pose_pending) take_pose(runtime);
            BoneXform bone;
            if (runtime->planned && compose_component_bone(runtime, index, &bone)) {
                const auto result = xform_mul(bone, relative);
                *location = result.pos;
                *rotation = rot_from_quat(result.rot);
                return true;
            }
            if (!runtime->particle_bones_current)
                runtime->particle_bones_current = compose_component_bones(runtime,&runtime->particle_bones);
            if (runtime->particle_bones_current) pose = &runtime->particle_bones;
        }
    }
    if (index >= pose->size()) return false;
    const auto result = xform_mul((*pose)[index],relative);
    *location = result.pos;
    *rotation = rot_from_quat(result.rot);
    return true;
}

namespace {
Vec3 transform_component_point(World& world, Object* component, Vec3 point, bool direction) {
    const auto axes = world.get_vec(component, "Scale3D");
    const float scale = world.get_float(component, "Scale");
    point = quat_rotate(quat_from_rot(world.get_rot(component, "Rotation")),
                        {point.x * axes.x * scale, point.y * axes.y * scale, point.z * axes.z * scale});
    if (!direction) {
        const auto offset = world.get_vec(component, "Translation");
        point = {point.x + offset.x, point.y + offset.y, point.z + offset.z};
    }
    return point;
}
}

bool animtree_component_to_world(World& world, Object* component, Object* owner,
                                 Vec3* value, bool direction) {
    if (!component || !owner || !value) return false;
    Vec3 point = transform_component_point(world, component, *value, direction);
    const auto binding = world.skeletal_attachment(component);
    if (binding.parent) {
        if (binding.socket.none()) return false;
        auto* tree = animtree_runtime(world, binding.parent);
        Vec3 center;
        Quat rotation;
        float scale;
        if (!tree || !tree->socket_transform(binding.socket, 1, &center, nullptr, &rotation, &scale)) {
            // The vehicle factory attaches to a bone by name, without
            // requiring a socket export or an active parent AnimTree.
            Rot3 local;
            if (world.linker().profile() != GameProfile::MirrorsEdge ||
                !animtree_visual_socket(world, binding.parent, binding.socket, &center, &local)) return false;
            rotation = quat_from_rot(local);
            scale = 1.f;
        }
        point = quat_rotate(rotation, {point.x * scale, point.y * scale, point.z * scale});
        if (!direction) point = {point.x + center.x, point.y + center.y, point.z + center.z};
        point = transform_component_point(world, binding.parent, point, direction);
    }
    if (!direction) {
        const auto pivot = world.get_vec(owner, "PrePivot");
        point = {point.x - pivot.x, point.y - pivot.y, point.z - pivot.z};
    }
    const auto axes = world.get_vec(owner, "DrawScale3D");
    const float scale = world.get_float(owner, "DrawScale");
    point = quat_rotate(quat_from_rot(world.get_rot(owner, "Rotation")),
                        {point.x * axes.x * scale, point.y * axes.y * scale, point.z * axes.z * scale});
    if (!direction) {
        const auto center = world.get_vec(owner, "Location");
        point = {point.x + center.x, point.y + center.y, point.z + center.z};
    }
    *value = point;
    return true;
}

bool animtree_mesh_matrix(World& w, Object* component, Vec3 origin, Rot3 angles, Mat4& out) {
    if (!component) return false;
    const auto basis = quat_from_rot(angles);
    Vec3 columns[] = {{1,0,0}, {0,1,0}, {0,0,1}, origin};
    for (int i = 0; i < 4; ++i) {
        auto v = quat_rotate(basis, columns[i]);
        if (!animtree_component_to_world(w, component, component->outer, &v, i != 3)) return false;
        out.m[i*4] = v.x;
        out.m[i*4+1] = v.y;
        out.m[i*4+2] = v.z;
    }
    return true;
}

bool animtree_world_socket(World& world, Object* component, Object* owner, Name socket,
                           Vec3* location, Rot3* rotation) {
    if (!component || !owner || socket.none()) return false;
    auto* tree = animtree_runtime(world, component);
    Vec3 center;
    Quat axes;
    if (!tree || !tree->socket_transform(socket, 1, &center, nullptr, &axes)) {
        Rot3 local;
        if (!animtree_visual_socket(world, component, socket, &center, &local)) return false;
        axes = quat_from_rot(local);
    }
    Vec3 x = quat_rotate(axes, {1, 0, 0});
    Vec3 y = quat_rotate(axes, {0, 1, 0});
    if (!animtree_component_to_world(world, component, owner, &center) ||
        !animtree_component_to_world(world, component, owner, &x, true) ||
        !animtree_component_to_world(world, component, owner, &y, true)) return false;
    if (location) *location = center;
    if (rotation) {
        int32_t angles[3];
        const float forward[] = {x.x, x.y, x.z};
        vector_to_rot(forward, angles);
        const Vec3 right = quat_rotate(quat_from_rot({angles[0], angles[1], 0}), {0,1,0});
        const Vec3 up = quat_rotate(quat_from_rot({angles[0], angles[1], 0}), {0,0,1});
        constexpr float units_per_rad = 65536.f / 6.28318530718f;
        const int32_t roll = ue_round(detmath::atan2(-(y.x*up.x + y.y*up.y + y.z*up.z),
                                                     y.x*right.x + y.y*right.y + y.z*right.z) * units_per_rad);
        *rotation = {angles[0], angles[1], roll};
    }
    return true;
}

void animtree_reset_component(World& world, Object* component) {
    world.dummy_muzzles_.erase(component);
    auto& trees = world.animtree_runtimes_;
    if (const auto it = trees.find(component); it != trees.end()) {
        // A captured plan can still borrow a mask even if its skeleton stays loaded.
        PlanReader::settle_all();
        trees.erase(it);
    }
}

const std::vector<Object*>& animtree_nodes(AnimTreeRuntime& tree) { return tree.nodes(); }
Object* animtree_find_node(AnimTreeRuntime& tree, Name node_name) { return tree.find_node(node_name); }
Object* animtree_find_skel_control(AnimTreeRuntime& tree, Name control_name) {
    return tree.find_skel_control(control_name);
}
Object* animtree_find_sequence(AnimTreeRuntime& tree, Name sequence_name) {
    return tree.find_sequence(sequence_name);
}
bool animtree_skinned_vertices(AnimTreeRuntime& tree, std::vector<SkelVertex>* out, Vec3* bmin,
                               Vec3* bmax) {
    return tree.skinned_vertices(out, bmin, bmax);
}

void animtree_set_frame_observer(AnimFrameObserver observer) {
    frame_observer() = std::move(observer);
}
bool animtree_has_frame_observer() { return bool(frame_observer()); }
std::string animtree_trace_line(const AnimFrameTrace& trace) {
    char buf[512];
    const int t_ms = int(trace.time * 1000.0f + 0.5f);
    const int speed = int(trace.speed * 100.0f + 0.5f);
    std::snprintf(buf, sizeof buf, "anim f%d t=%dms move=%s speed=%d.%02d leaves:", trace.frame,
                  t_ms, movement_name(trace.movement_state), speed / 100, speed % 100);
    std::string out = buf;
    if (trace.leaves.empty()) out += " none";
    for (const AnimLeaf& leaf : trace.leaves) {
        const int w = int(leaf.weight * 1000.0f + 0.5f);
        const int at = int(leaf.time * 1000.0f + 0.5f);
        const int len = int(leaf.length * 1000.0f + 0.5f);
        std::snprintf(buf, sizeof buf, " %s w=%dpm t=%d/%dms%s", leaf.sequence.c_str(), w, at, len,
                      leaf.looping ? " loop" : "");
        out += buf;
    }
    return out;
}
void animtree_set_trace_options(bool want_pose, int every) {
    trace_want_pose() = want_pose;
    trace_every() = every;
}
void animtree_set_trace_in_place(bool in_place) { trace_in_place() = in_place; }
void animtree_set_speed_rate(bool enabled) { speed_rate_enabled() = enabled; }
bool animtree_speed_rate() { return speed_rate_enabled(); }

void animtree_bind_blade_probe(Linker& lk, Object* component) {
    auto* sets = get_array(component,"AnimSets");
    auto* combat = lk.find("CH_Alice.AS_AliceW_Combat_MB");
    if (!sets || !combat) return;
    for (int i = 0; i < sets->num; ++i)
        if (array_object(sets,i) == combat) return;
    array_resize(*sets,sets->num+1,sizeof(Object*));
    static_cast<Object**>(sets->data)[sets->num-1] = combat;
    note_reference(component, combat);
    build_seq_associations(cache(lk), component);
}

void animtree_preload(Linker& lk, bool defer_optional_clips, bool blade_probe, bool retain_deferred_clips) {
    AnimCache& c = cache(lk);
    if (c.preloaded) return;
    if (lk.profile() == GameProfile::MirrorsEdge) {
        // The player does not exist until after the package streams close.
        // Retain only the bodies reachable through the tutorial pawn defaults.
        Class* pawn = lk.find_class("TdGame.TdTutorialPawn");
        std::vector<Object*> assets;
        std::unordered_set<Object*> seen;
        auto add = [&](Object* asset) {
            if (asset && seen.insert(asset).second) assets.push_back(asset);
        };
        for (auto name : {"Mesh1p", "Mesh1pLowerBody", "Mesh3p"}) {
            auto* component = pawn ? get_object(pawn->cdo, name) : nullptr;
            auto* mesh = get_object(component, "SkeletalMesh");
            if (!mesh) throw VmError{std::string("missing PC player mesh: ") + name};
            add(mesh);
            for (auto* target : morph_targets(component)) add(target);
            auto* sets = get_array(component, "AnimSets");
            for (int i = 0; sets && i < sets->num; ++i) {
                auto* clips = get_array(array_object(sets, i), "Sequences");
                for (int j = 0; clips && j < clips->num; ++j) add(array_object(clips, j));
            }
        }
        animtree_retain_native_assets(lk, assets, "Tutorial_p");
        c.preloaded = true;
        return;
    }
    c.preloaded = true;
    // The checkpoint can point the pawn at the London archetype component,
    // whose mesh (SK_AliceL) and AnimSet (AS_AliceL_Movement_MB) are not the
    // CDO's. Prepare both sets while their package bodies are still available.
    auto preload_component = [&](Object* component, bool wonderland) {
        if (!component) return;
        if (blade_probe && wonderland) animtree_bind_blade_probe(lk,component);
        build_seq_associations(c, component);
        Object* mesh_object = get_object(component, "SkeletalMesh");
        MeshEntry* mesh = nullptr;
        if (mesh_object) ensure_mesh(c, mesh_object, &mesh);
        Object* tree = get_object(component, "AnimTreeTemplate");
        if (!tree) return;
        std::vector<Object*> nodes;
        collect_nodes(c, tree, &nodes);
        std::set<Object*> seq_objects;
        std::set<Object*> core_sequences;
        for (const char* n : {"AliceW_Idle", "AliceW_Walk", "AliceW_Run", "AliceL_Idle",
                              "AliceL_Walk", "AliceL_Run", "AliceW_Idle_Random_1",
                              "AliceW_Idle_Random_2", "AliceW_Idle_Random_3",
                              "AliceW_Idle_Random_4", "AliceW_Idle_Random_5",
                              "AliceW_Idle_Random_6"})
            if (auto* clip = find_sequence_object(component, names().make(n))) core_sequences.insert(clip);
        seq_objects = core_sequences;
        for (Object* node : nodes) {
            const Name name = get_name(node, "AnimSeqName");
            if (!name.none())
                if (auto* clip = find_sequence_object(component, name)) seq_objects.insert(clip);
        }
        // A streamed cinematic can bind the shared London fast walk even
        // when the startup London tree does not name it. Keep its tail in
        // the defer set so the later AnimTree can resolve the authored clip
        // without rereading AliceGame after package release.
        if (defer_optional_clips && !wonderland) {
            if (auto* clip = find_sequence_object(component, names().make("AliceL_Walk_Fast")))
                seq_objects.insert(clip);
        }
        // The blade probe plays three combat clips; keep them with the core set.
        if (blade_probe && wonderland)
            for (const char* name : blade_probe_clips)
                if (auto* clip = find_sequence_object(component, names().make(name))) {
                    core_sequences.insert(clip);
                    seq_objects.insert(clip);
                }
        if (!mesh) return;
        for (Object* set : c.seq_set.sets()) {
            std::vector<std::string>* bones = nullptr;
            ensure_set_bones(c, set, &bones);
        }
        std::vector<Object*> deferred;
        for (Object* seq : seq_objects) {
            if (defer_optional_clips && !core_sequences.count(seq)) {
                auto& entry = c.sequences[seq];
                if (!entry.attempted && !entry.startup_mesh) entry.startup_mesh = mesh_object;
                deferred.push_back(seq);
                continue;
            }
            SeqBinding* entry = nullptr;
            ensure_sequence(c, seq, nullptr, mesh, &entry);
        }
        if (retain_deferred_clips) animtree_retain_native_assets(lk, deferred, {});
    };
    // London first: the AliceL sequences are then mapped by bone name against
    // SK_AliceL before the CDO pass maps anything against SK_AliceW.
    preload_component(
        lk.find("CHAR_ArcheTypes.Archetype_AliceLondon.AlicePawnSkeletalMeshComponent"),false);
    preload_component(lk.find("AliceGame.Default__AlicePawn.AlicePawnSkeletalMeshComponent"),true);

    // The W1 stock Vorpal combo and its transition clips can be assigned by
    // script. Decode their keys now, and keep the first live tree's binding.
    auto* combat_set = lk.find("CH_Alice.AS_AliceW_Combat_MB");
    const auto* combat_sequences = get_array(combat_set, "Sequences");
    if (combat_sequences && combat_sequences->data) {
        const Name attacks[] = {names().make("AliceW_WP1_Mele_Attack_1_A"),
                                names().make("AliceW_WP1_Mele_Attack_1_B"),
                                names().make("AliceW_WP1_Mele_Attack_2_A"),
                                names().make("AliceW_WP1_Mele_Attack_2_B"),
                                names().make("AliceW_WP1_Mele_Attack_5_A"),
                                names().make("AliceW_WP1_Mele_Attack_5_B")};
        for (int32_t i = 0; i < combat_sequences->num; ++i) {
            Object* seq = array_object(combat_sequences, i);
            const Name name = get_name(seq, "SequenceName");
            if (std::find(std::begin(attacks), std::end(attacks), name) != std::end(attacks))
                decode_sequence(c, seq);
        }
    }
}

namespace {

class AnimDependencies {
public:
    explicit AnimDependencies(Linker& lk)
        : mesh_(lk.find_class("Engine.SkeletalMesh")),
          sequence_(lk.find_class("Engine.AnimSequence")),
          anim_set_(lk.find_class("Engine.AnimSet")),
          component_(lk.find_class("Engine.SkeletalMeshComponent")),
          special_move_(lk.find_class("AliceGame.AliceSpecialMove")) {
        for (const char* path : {"Engine.Pawn", "Engine.Weapon", "AliceGame.Umbrella",
                                 "AliceGame.AliceGameNPCAttachedActor", "Engine.ActorFactory",
                                 "Engine.SequenceObject", "Engine.Prefab", "Engine.PrefabInstance",
                                 "Engine.Controller", "Engine.SkeletalMeshActor",
                                 "Engine.MorphSkeletalMeshActor"}) {
            if (const auto* cls = lk.find_class(path)) level_owners_.push_back(cls);
        }
        // The pawn's SpecialMoveClasses point to defaults whose configured
        // clips are selected by script, not by the starting animation tree.
        for (const char* path : {"Engine.AnimNode", "Engine.AnimTree", "AliceGame.AliceSpecialMove"})
            if (const auto* cls = lk.find_class(path)) animation_owners_.push_back(cls);
    }

    void collect_level_object(Object* object) {
        if (object && is_a_one_of(*object, level_owners_)) collect(object);
    }

    void collect(Object* object) {
        if (!object) return;
        if (sequence_ && object->is_a(sequence_)) {
            sequences_.insert(object);
            return;
        }
        if (mesh_ && object->is_a(mesh_)) {
            meshes_.insert(object);
            return;
        }
        if (anim_set_ && object->is_a(anim_set_)) {
            sets_.insert(object);
            return;
        }
        if (object->kind == ObjKind::Class) {
            if (visited_.insert(object).second) {
                auto* cls = static_cast<Class*>(object);
                collect(cls->cdo);
                for (auto* move = cls; special_move_ && class_is_a(move, special_move_);
                     move = move->super_class())
                    if (move_classes_.insert(move).second) collect_move_script(*move);
            }
            return;
        }
        if (!object->props || !object->cls || !is_dependency_owner(object) ||
            !visited_.insert(object).second) return;
        collect(object->archetype);
        collect_fields(object->cls, object->props);
    }

    std::vector<Object*> selection() {
        for (auto* set : sets_) {
            const auto* seqs = get_array(set, "Sequences");
            if (!seqs || !seqs->data) continue;
            for (int32_t i = 0; i < seqs->num; ++i) {
                auto* seq = array_object(seqs, i);
                if (seq && names_.count(name_key(get_name(seq, "SequenceName"))))
                    sequences_.insert(seq);
            }
        }
        sequences_.insert(meshes_.begin(), meshes_.end());
        return export_order(sequences_);
    }

private:
    static bool is_a_one_of(const Object& object, const std::vector<const Class*>& classes) {
        return std::any_of(classes.begin(), classes.end(),
                           [&](const Class* cls) { return object.is_a(cls); });
    }

    void add_name(Name name) {
        if (!name.none()) names_.insert(name_key(name));
    }

    void collect_move_script(const Struct& owner) {
        for (const Field* child = owner.children; child; child = child->next) {
            if (child->kind == ObjKind::State) {
                collect_move_script(*static_cast<const State*>(child));
            } else if (child->kind == ObjKind::Function) {
                const auto& code = static_cast<const Function*>(child)->script;
                ScriptVisitor visitor;
                visitor.on_token = [&](int32_t offset, uint8_t token) {
                    if (token == EX_NameConst && size_t(offset) + 1 + sizeof(Name) <= code.size())
                        add_name(mem_name(code.data() + offset + 1));
                };
                walk_script(code, visitor, nullptr);
            }
        }
    }

    static std::vector<Object*> export_order(const std::unordered_set<Object*>& assets) {
        std::vector<Object*> ordered(assets.begin(), assets.end());
        std::sort(ordered.begin(), ordered.end(), [](Object* a, Object* b) { return a->id < b->id; });
        return ordered;
    }

    bool is_dependency_owner(const Object* object) const {
        return (component_ && object->is_a(component_)) ||
               is_a_one_of(*object, level_owners_) || is_a_one_of(*object, animation_owners_);
    }

    void collect_fields(const Struct* type, const uint8_t* bytes) {
        for (const Property* property : type->all_props)
            for (int32_t i = 0; i < property->array_dim; ++i)
                collect_value(property, bytes + property->offset + size_t(i) * property->elem_size);
    }

    void collect_value(const Property* property, const uint8_t* bytes) {
        switch (property->pk) {
            case PropKind::Name: {
                Name name;
                std::memcpy(&name, bytes, sizeof name);
                add_name(name);
                break;
            }
            case PropKind::Object:
            case PropKind::Class:
            case PropKind::Component: {
                Object* object = nullptr;
                std::memcpy(&object, bytes, sizeof object);
                collect(object);
                break;
            }
            case PropKind::Struct:
                if (const auto* type = prop_struct_type(property)) collect_fields(type, bytes);
                break;
            case PropKind::Array: {
                const auto& array = *reinterpret_cast<const ScriptArray*>(bytes);
                const auto* inner = prop_inner(property);
                if (!inner || !array.data) break;
                const auto* data = static_cast<const uint8_t*>(array.data);
                const size_t stride = prop_element_stride(inner);
                for (int32_t i = 0; i < array.num; ++i)
                    collect_value(inner, data + size_t(i) * stride);
                break;
            }
            default:
                break;
        }
    }

    const Class* mesh_;
    const Class* sequence_;
    const Class* anim_set_;
    const Class* component_;
    const Class* special_move_;
    std::vector<const Class*> level_owners_;
    std::vector<const Class*> animation_owners_;
    std::unordered_set<Object*> visited_;
    std::unordered_set<Class*> move_classes_;
    std::unordered_set<Object*> meshes_;
    std::unordered_set<Object*> sequences_;
    std::unordered_set<uint64_t> names_;
    std::unordered_set<Object*> sets_;
};

// A cooked per-level manifest can resolve its package/export rows to this
// same selection. Staging does not depend on how the references were found.
void retain_native_asset_selection(AnimCache& c, Object* const* assets, size_t count,
                                   const std::string& referencing_level, bool compress_sequences,
                                   NativeExportEncoder& encoder) {
    std::string error;
    for (size_t j = 0; j < count; ++j) {
        auto* object = assets[j];
        if (!object || !object->package || object->export_index < 0) continue;
        auto& package = *object->package;
        const auto i = size_t(object->export_index);
        if (i >= package.exports().size()) continue;
        const auto& info = package.exports()[i];
        if (info.serial_size <= 0 || (info.object_flags & RF_ClassDefaultObject) ||
            package.retained_native_export_bytes(i)) continue;
        const bool sequence = package.index_name(info.class_index) == names().make("AnimSequence");
        bool decoded = false;
        if (sequence) {
            const auto found = c.sequences.find(object);
            decoded = found != c.sequences.end() && found->second.ok;
        } else {
            const auto found = c.meshes.find(object);
            decoded = found != c.meshes.end() && found->second.ok;
        }
        if (decoded || package.promote_native_asset(i)) continue;
        // A shared package released at startup cannot serve a streamed level's
        // reference later. Report the miss now instead of at first use.
        if (package.released()) {
            const std::string by = referencing_level.empty() ? "a later level" : referencing_level;
            package.report_native_export_error(
                i, ("released before " + by + " referenced it; neither retained nor decoded").c_str());
            continue;
        }
        if (encoder.chapter && encoder.shared && compress_sequences) {
            auto* pack = AnimationPack::common_index(package.name()) < AnimationPack::shared_count
                ? encoder.shared : encoder.chapter;
            if (pack->retain(package, i, sequence, *encoder.chapter)) continue;
        }
        bool retained = false;
        if (sequence) {
            CookedBody body;
            bool found_tail;
            {
                auto* times = animation_retention;
                if (times) ++times->reads;
                ActivationCounter read(times ? &times->read_us : nullptr);
                found_tail = read_cooked_body(package, i, &body) && body.tail < body.size;
            }
            retained = package.retain_native_tail(i, std::move(body.owned), found_tail ? body.tail : 0,
                                                  compress_sequences ? &encoder : nullptr);
            error = std::move(body.error);
        } else {
            retained = package.retain_native_export(i, &error, &encoder);
        }
        if (!retained) package.report_native_export_error(i, error.c_str());
    }
}

}  // namespace

void animtree_retain_native_assets(Linker& lk, const std::vector<Object*>& assets,
                                  const std::string& referencing_level, bool compress_sequences) {
    NativeExportEncoder encoder;
    retain_native_asset_selection(cache(lk), assets.data(), assets.size(), referencing_level, compress_sequences, encoder);
}

void animtree_retain_native_asset(Linker& lk, Object* asset, const std::string& by, NativeExportEncoder& encoder) {
    retain_native_asset_selection(cache(lk), &asset, 1, by, true, encoder);
}

std::vector<Object*> animtree_level_assets(Linker& lk, const std::vector<Object*>& objects,
                                                  const std::vector<std::string>& level_packages) {
    AnimDependencies dependencies(lk);
    const auto* mover_class = lk.find_class("Engine.InterpActor");
    const auto* static_mesh = lk.find_class("Engine.StaticMesh");
    for (auto* object : objects) {
        if (!object) continue;
        if (retail_extent_enabled() && object->is_a(static_mesh))
            retain_static_mesh_trace_data(object);
        if (!level_packages.empty() && (!object->package ||
            std::find(level_packages.begin(), level_packages.end(), object->package->name()) ==
                level_packages.end())) continue;
        dependencies.collect_level_object(object);
        // GetPhysMatFromInterpActor resolves LOD0 element zero unless the
        // live component supplies an override. The collision cache holds
        // the mover geometry, not that material reference.
        if (object->is_a(mover_class)) {
            const auto* field = object->cls->find_prop(names().make("StaticMeshComponent"));
            Object* component = nullptr;
            if (object->props && field && (field->pk == PropKind::Component || field->pk == PropKind::Object))
                std::memcpy(&component, object->props + field->offset, sizeof component);
            if (component && component->props) {
                const auto* mesh = component->cls->find_prop(names().make("StaticMesh"));
                Object* asset = nullptr;
                if (mesh && mesh->pk == PropKind::Object)
                    std::memcpy(&asset, component->props + mesh->offset, sizeof asset);
                if (asset) static_mesh_first_material(lk, asset);
            }
        }
    }
    // Alice can switch weapons and outfits from the checkpoint and inventory
    // without a reference from the current level's actor array.
    for (const char* path : {"AliceGame.Default__AlicePawn", "AliceGame.Default__VorpalBlade",
                             "AliceGame.Default__Umbrella", "AliceGame.Default__EyeStaff",
                             "CHAR_ArcheTypes.Archetype_AliceLondon",
                             "CHAR_ArcheTypes.Archetype_AliceWonderland"})
        dependencies.collect(lk.find(path));
    return dependencies.selection();
}

#ifndef __vita__
std::vector<Object*> animtree_legacy_level_selection(Linker& lk, const std::vector<std::string>& levels) {
    return animtree_level_assets(lk, lk.objects(), levels);
}
#endif

void animtree_retain_level_assets(Linker& lk, const std::vector<Object*>& objects,
                                 const std::vector<std::string>& level_packages,
                                 const std::string& referencing_level,
                                 bool compress_sequences) {
    animtree_retain_native_assets(lk, animtree_level_assets(lk, objects, level_packages),
                                  referencing_level, compress_sequences);
}

AnimAssetMemory animtree_asset_memory(const Linker& lk) {
    AnimAssetMemory memory;
    for (const auto& pkg : lk.packages()) {
        for (size_t i = 0; i < pkg->exports().size(); ++i) {
            const auto retained = pkg->retained_native_export_bytes(i);
            if (!retained) continue;
            const auto cls = pkg->index_name(pkg->exports()[i].class_index);
            AnimAssetClassMemory* totals = nullptr;
            if (cls == names().make("AnimSequence")) totals = &memory.sequence;
            if (cls == names().make("SkeletalMesh")) totals = &memory.mesh;
            if (!totals) continue;
            ++totals->retained;
            totals->cooked_bytes += pkg->exports()[i].serial_size;
            totals->retained_bytes += retained;
        }
    }
    const AnimCache* c = find_cache(lk);
    if (!c) return memory;
    for (const auto& pair : c->sequences) {
        auto& totals = memory.sequence;
        const auto& entry = pair.second;
        if (!entry.ok) continue;
        ++totals.decoded;
        totals.decoded_bytes += sizeof(entry) + entry.seq.tracks.capacity() * sizeof(AnimTrack);
        for (const auto& track : entry.seq.tracks)
            totals.decoded_bytes += track.pos.capacity() * sizeof(Vec3) +
                                    track.rot.memory();
    }
    for (const auto& pair : c->meshes) {
        auto& totals = memory.mesh;
        const auto& entry = pair.second;
        if (!entry.ok) continue;
        ++totals.decoded;
        const auto& mesh = entry.mesh;
        totals.decoded_bytes += sizeof(entry) + mesh.bones.capacity() * sizeof(SkelBone) +
                                mesh.vertices.capacity() * sizeof(SkelVertex) +
                                mesh.indices.capacity() * sizeof(uint16_t) +
                                mesh.sections.capacity() * sizeof(SkelSection) +
                                mesh.materials.capacity() * sizeof(Object*);
    }
    return memory;
}

void animtree_measure_deferred_decodes(Linker& lk, bool enable) {
    cache(lk).measure_deferred_decodes = enable;
}
const AnimAssetDecodeSample& animtree_largest_deferred_sequence(const Linker& lk) {
    static const AnimAssetDecodeSample none;
    const auto* c = find_cache(lk);
    return c ? c->largest_deferred_sequence : none;
}
const AnimAssetDecodeSample& animtree_largest_deferred_mesh(const Linker& lk) {
    static const AnimAssetDecodeSample none;
    const auto* c = find_cache(lk);
    return c ? c->largest_deferred_mesh : none;
}

// 00B55D50: each actor ticks, then its components (00B54910), then the next actor. So the timer of a weapon, whose actor
// comes later, starts a clip that moves from the next tick.
bool animtree_ticks_with_actor(World& world, const Object* pawn) {
    return world.linker().profile() == GameProfile::MirrorsEdge && pawn &&
           (apt::is_a(pawn, "TdBotPawn") || apt::is_a(pawn, "TdPlayerPawn"));
}

void animtree_world_tick(World& world, float dt, Object* only) {
    const auto* prepared = find_cache(world.linker());
    if (!prepared || !prepared->preloaded) return;
    Class* pawn_class = world.pawn_class();
    // Membership only. Keep the pawn/component visitation order and give
    // nested ticks their own storage while script callbacks are running.
    std::vector<Object*> seen;
    seen.swap(cache(world.linker()).seen_components);
    size_t cursor = 0;
    while (Object* a = only ? cursor++ ? nullptr : only : world.next_actor_of_class(pawn_class, &cursor)) {
        if (!world.is_live(a) || !a->props || !a->cls) continue;
        if (!only && animtree_ticks_with_actor(world, a)) continue;
        if (pawn_class && !a->is_a(pawn_class)) continue;
        // Only possessed pawns animate; the level also holds archetype
        // previews with the same component path but no controller.
        if (!world.get_object(a, "Controller")) continue;
        // UE3 ticks an actor's components only when the actor itself ticked,
        // so a SetTickIsDisabled pawn's mesh does not animate either.
        if (world.get_bool(a, "bTickIsDisabled") || world.bot_in_setup(a)) continue;
        auto tick_component = [&](Object* comp) {
            if (!comp || !world.get_object(comp, "AnimTreeTemplate")) return;
            if (std::find(seen.begin(), seen.end(), comp) != seen.end()) return;
            seen.push_back(comp);
            auto* rt = animtree_runtime(world, comp);
            if (!rt) return;
            rt->tick(dt);
            if (const auto* figure = rt->ragdoll()) me_tell_fallen(world, a, comp, *figure);
        };
        auto* body = world.get_object(a, "Mesh");
        tick_component(body);
        // The transform of a component is renewed after its tick, with the turn that its clip gave him.
        if (only && body && world.is_live(a)) me_place_body(world, a, body);
        if (world.linker().profile() == GameProfile::MirrorsEdge) {
            tick_component(world.get_object(a, "Mesh1p"));
            tick_component(world.get_object(a, "Mesh3p"));
            // PlayCustomWeaponAnimation drives a separate slot on the
            // equipped mesh. Advance it once, after its owning pawn; TickAnimNodes
            // enforces bPauseAnims / bTickDuringPausedAnims per node.
            auto* weapon = world.get_object(a, "Weapon");
            auto* mesh = world.get_object(weapon, "Mesh");
            if (mesh && world.is_live(weapon) && !world.get_bool(weapon, "bTickIsDisabled") &&
                world.skeletal_attachment(mesh).parent)
                tick_component(mesh);
        }
    }
    seen.clear();
    seen.swap(cache(world.linker()).seen_components);
}

size_t animtree_runtime_count(const World& world) { return world.animtree_runtimes_.size(); }
const Linker* animtree_cache_linker(const Linker& lk) { return find_cache(lk) ? &lk : nullptr; }

void animtree_release_world(World& world) {
    world.dummy_muzzles_.clear();
    if (!world.animtree_runtimes_.empty()) PlanReader::settle_all();
    world.animtree_runtimes_.clear();
}

uint64_t animtree_departure_poses;

void animtree_remove_level(World& world, const ObjectSet& removed) {
    auto& c = cache(world.linker());
    // What a waiting plan can name: the clips and the skeletons of the cache.
    std::vector<const SeqBinding*> clips;
    std::vector<const SkelMesh*> skeletons;
    for (auto& [sequence, entry] : c.sequences) {
        const bool leaves = removed.count(sequence);
        if (removed.count(entry.startup_mesh)) entry.startup_mesh = nullptr;
        for (const auto& [mesh, binding] : entry.bindings)
            if (leaves || removed.count(mesh)) clips.push_back(&binding);
    }
    for (const auto& [mesh, entry] : c.meshes) if (removed.count(mesh)) skeletons.push_back(&entry.mesh);
    const auto among = [](const auto& list, const auto* one) {
        return std::find(list.begin(), list.end(), one) != list.end();
    };
    const auto names_departing = [&](const PosePlan& plan) {
        return among(skeletons, plan.mesh) || among(skeletons, plan.reference) ||
            (!clips.empty() && std::any_of(plan.clips.begin(), plan.clips.end(),
                [&](const ClipPose& pose) { return among(clips, pose.clip); }));
    };
    bool settled = unload_slow || !clips.empty() || !skeletons.empty();
    if (settled) PlanReader::settle_all();
    // Drop trees whose topology or mesh is leaving the world. A sequence
    // lookup can be invalidated separately without resetting live slot blends.
    world.dummy_muzzles_.clear();
    for (auto it = world.animtree_runtimes_.begin(); it != world.animtree_runtimes_.end();) {
        auto& runtime = *it->second->impl();
        const bool lost_tree = removed.count(runtime.component) || removed.count(runtime.owner) ||
            removed.count(runtime.mesh_object) || removed.count(runtime.tree_root) ||
            removed.count(get_object(runtime.component, "AnimTreeTemplate")) ||
            std::any_of(runtime.nodes.begin(), runtime.nodes.end(), [&](Object* node) {
                return removed.count(node);
            });
        if (!runtime.init_ok || lost_tree) {
            if (!settled) {
                PlanReader::settle_all();
                settled = true;
            }
            it = world.animtree_runtimes_.erase(it);
            continue;
        }
        if (runtime.planned && (unload_slow || names_departing(runtime.plan))) {
            ++animtree_departure_poses;
            build_pose(&runtime);
        }
        for (size_t ni = 0; ni < runtime.node_sequences.size(); ++ni)
            if (removed.count(runtime.node_sequences[ni]))
                cache_node_sequence(&runtime, ni, runtime.node_sequence_name[ni], nullptr);
        ++it;
    }
    for (World* other : live_worlds())
        if (other != &world && &other->linker() == &world.linker()) animtree_release_world(*other);
    c.ahead.drop(removed);
    erase_keys(c.meshes, removed);
    erase_keys(c.socket_skeletons, removed);
    erase_keys(c.mesh_boxes, removed);
    erase_keys(c.sequences, removed);
    erase_keys(c.set_bones, removed);
    c.seq_set.remove(removed);
    c.faces.remove(removed);
    if (!clips.empty()) for (auto& entry : c.sequences) erase_keys(entry.second.bindings, removed);
}

namespace {
// Runtimes point into their linker's cache: release them before dropping it.
void drop_cache(Linker& lk) {
    for (World* world : live_worlds())
        if (&world->linker() == &lk) animtree_release_world(*world);
    PlanReader::settle_all();
    lk.animation_cache().reset();
}
}  // namespace

MeFaces& animtree_faces(Linker& linker) { return cache(linker).faces; }

void animtree_teardown() {
    for (World* world : live_worlds()) drop_cache(world->linker());
}

void animtree_attach_world(World& world) { live_worlds().push_back(&world); }

void animtree_detach_world(World& world) {
    animtree_release_world(world);
    auto& worlds = live_worlds();
    worlds.erase(std::remove(worlds.begin(), worlds.end(), &world), worlds.end());
    // The last world on a linker drops that linker's cache; a later world
    // preloads and rebuilds from scratch. Other linkers keep theirs.
    Linker& lk = world.linker();
    if (std::none_of(worlds.begin(), worlds.end(), [&](World* w) { return &w->linker() == &lk; }))
        drop_cache(lk);
}

}  // namespace amr
