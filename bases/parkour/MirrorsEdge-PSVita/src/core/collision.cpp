#include "activation_timing.h"
#include "step_watch.h"
// Collision geometry: cooked level data -> world-space triangles -> BVH.
//
// Layouts implemented (package version 690, engine 6759, Xenon and CookedPS3):
//   UModel    : bounds 28 B, Vectors/Points bulk (12 B), Nodes bulk (64 B:
//               FPlane, iVertPool, iSurf, iVertexIndex, component indices,
//               iChild[3], iCollisionBound, iZone[2], NumVertices, NodeFlags,
//               iLeaf[2]), one object ref, Surfs (60 B each), Verts bulk
//               (16 B: pVertex, iSide, ShadowTexCoord). Vertex positions are
//               Points[pVertex]; node polygons are fan triangulated.
//   UPolys    : [NetIndex][tag list][Num][Max][ElementOwner] then FPoly:
//               Base/Normal/TextureU/TextureV (16 B each), Vertices array,
//               PolyFlags, Actor, ItemName, Material, iLink, iBrushPoly,
//               ShadowMapScale, LightingChannels, LightmassSettings (36 B),
//               RulesetVariation (8 B) -> 132 + 12*NumVertices bytes.
//   StaticMesh: FBoxSphereBounds, BodySetup, kDOP nodes bulk, kDOP triangles
//               bulk (4 x uint16: i0,i1,i2, material), InternalVersion, LODs.
//               LOD0: bulk data header, sections, VertexStream (12 B positions)
//               and UV stream. The kDOP triangle indices address LOD0 positions.
//   KAggregateGeom (from RB_BodySetup, via the instance layer): ConvexElems
//               (VertexData + FaceTriData), BoxElems, SphereElems, SphylElems.
//
// All triangle vertices are transformed to world space at build time; the
// query code never touches packages.
#include "collision.h"
#include "component_time.h"
#include "octree_order.h"
#include "hull_check.h"
#include "pc_placement.h"
#include "collision_instanced.h"
#include "collision_solids.h"
#include "pose_blocks.h"
#include "me_navigation.h"
#include "object_set.h"
#include <functional>
#include <map>
#include <optional>
#include <tuple>
#include <stdexcept>

#include "perf.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "linker.h"
#include "me_mesh_bodies.h"
#include "me_placement.h"
#include "mesh.h"
#include "names.h"
#include "package.h"
#include "props.h"
#include "stream.h"
#include "test_switch.h"
#include "ue_math.h"
#include "detmath.h"
#include "host_checks.h"

namespace amr {
#ifdef __vita__
bool pose_slow = false;
bool mover_tree_slow = false;
bool mover_rows_slow = false;
bool mover_mark_slow = false;
bool probe_batch_slow = false;
bool wide_window_slow = false;
bool box_faces_old = false;
bool ray_triangles = false;
bool batch_groups_slow = false;
bool component_index_slow = false;
bool no_moving_hull = false;
#else
bool pose_slow = std::getenv("ME_POSE_SLOW") != nullptr;
bool mover_tree_slow = std::getenv("ME_MOVER_TREE_SLOW") != nullptr;
bool mover_rows_slow = std::getenv("ME_MOVER_ROWS_SLOW") != nullptr;
bool mover_mark_slow = std::getenv("ME_MOVER_MARK_SLOW") != nullptr;
bool probe_batch_slow = std::getenv("ME_PROBE_BATCH_SLOW") != nullptr;
bool wide_window_slow = std::getenv("ME_WIDE_WINDOW_SLOW") != nullptr;
bool box_faces_old = std::getenv("ME_BOX_FACES_OLD") != nullptr;
bool ray_triangles = std::getenv("ME_RAY_TRIANGLES") != nullptr;
bool batch_groups_slow = std::getenv("ME_BATCH_GROUPS_SLOW") != nullptr;
bool component_index_slow = std::getenv("ME_COMPONENT_INDEX_SLOW") != nullptr;
bool no_moving_hull = std::getenv("ME_NO_MOVING_HULL") != nullptr;
#endif

struct MeshData {
    bool simple_line = true, simple_box = true;
    bool parsed = false;
    bool ok = false;
    std::vector<Vec3> verts;      // LOD0 positions addressed by kDOP triangles
    std::vector<Vec3> prim_verts; // BodySetup primitive vertices
    struct PrimTri {
        int32_t a = 0, b = 0, c = 0;
        CollisionSource source = CollisionSource::StaticMesh;
        uint8_t section = 0;
        uint8_t split = 0;  // of the kDOP tree, see alc3::Triangle
    };
    std::vector<PrimTri> tris;   // kDOP, indices into verts
    std::vector<PrimTri> prims;  // convex/box/sphere, indices into prim_verts
    Object* body_setup = nullptr;
    int32_t first_material = 0;
    std::vector<int32_t> materials;  // the words of an alc3::MeshMaterials
    size_t boxes = 0, spheres = 0, sphyls = 0, convex_hulls = 0;
};

struct CollisionAssetCache {
    std::unordered_map<size_t, TerrainAlphaMaps> terrain;
    std::unordered_map<size_t, MeshData> meshes;
    std::unordered_map<size_t, int32_t> first_materials;
    struct Slot { int32_t number, reference; };
    std::unordered_map<size_t, std::vector<Slot>> slots;

    static CollisionAssetCache* get(const Package& package) {
        return package.collision_assets_.get();
    }

    static CollisionAssetCache& prepare(Package& package) {
        if (!package.collision_assets_) package.collision_assets_ = std::make_shared<CollisionAssetCache>();
        return *package.collision_assets_;
    }

    static void seed_bounds(Package& package, size_t index, const uint8_t* bounds);
};

KdopEntry retail_kdop_entry(float enter, float leave, float exit_dot, bool nearly_parallel) {
    if (enter >= 0.f) return KdopEntry::EntryAxis;
    if (nearly_parallel) return KdopEntry::CloseAxis;
    if (leave < -enter && exit_dot > 0.f) return KdopEntry::Reject;
    return KdopEntry::AgainstTravel;
}

float retail_trace_time(float raw, float distance, bool accurate, bool kdop) {
    const float backup = accurate || distance <= 0.f
        ? 0.f : std::clamp(.1f * distance, .1f, kdop ? 4.f : 1.f) / distance;
    return std::clamp(raw - backup, 0.f, 1.f);
}

uint64_t mover_mark = 0;
namespace {
uint64_t mover_marks_given = 0;  // a mark is never used twice
bool places_mover(const Object* o) {
    static const Name want = names().make("DynamicSMActor");  // of InterpActor, and of KActor, which a script or its body moves
    const auto of_class = [](const Class* cls) {
        if (!cls->mover) {
            cls->mover = 1;
            for (const Class* c = cls; c; c = c->super_class())
                if (c->name == want) cls->mover = 2;
        }
        return cls->mover == 2;
    };
    if (!o || !o->cls) return false;
    return of_class(o->cls) || (o->outer && o->outer->cls && of_class(o->outer->cls));
}
}  // namespace
MoverMarkScope::MoverMarkScope() { mover_mark = mover_mark_slow ? 0 : ++mover_marks_given; }
void note_mover_store(const Object* owner, bool lent) {
    if (!mover_mark || !places_mover(owner)) return;
    mover_mark = lent ? 0 : ++mover_marks_given;
}

namespace { bool cooked_flags_mode = false; }
void set_cooked_collision_flags(bool enabled) { cooked_flags_mode = enabled; }
bool cooked_collision_flags() { return cooked_flags_mode; }
namespace {

// How far past the nearest Minkowski boundary a sweep may start and still be
// treated as riding on that surface rather than overlapping the solid. A slide
// that ends on a contact leaves at most this much; a deeper overlap still blocks.
constexpr float kBoundarySlack = 0.05f;
// Minimum inward component as a fraction of travel, for unit contact normals.
// A projected slide can retain a small inward component from float rounding.
constexpr float kGrazeFraction = 1e-3f;
// A contact whose face is this flat is a floor or a walkable ramp
// (Engine.Pawn.WalkableFloorZ 0.7). Those keep the old face-normal path so the
// pawn's floor snap stays bit-identical; the graze rule is for walls, jambs and
// the furniture corners a walking pawn slides along.
constexpr float kWalkableFaceZ = 0.7f;

inline Vec3 v3(float x, float y, float z) { return Vec3{x, y, z}; }
inline Vec3 add(const Vec3& a, const Vec3& b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline Vec3 sub(const Vec3& a, const Vec3& b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline Vec3 mul(const Vec3& a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
inline float length(const Vec3& a) { return detmath::sqrt(dot(a, a)); }
inline Vec3 normalize(const Vec3& a) {
    const float l = length(a);
    return l > 1e-20f ? mul(a, 1.0f / l) : v3(0, 0, 0);
}
inline float max3(float a, float b, float c) { return std::max(a, std::max(b, c)); }
inline float min3(float a, float b, float c) { return std::min(a, std::min(b, c)); }

// ---------------------------------------------------------------------------
// Big-endian readers over an export body
// ---------------------------------------------------------------------------
bool in_range(size_t pos, size_t need, size_t size) { return pos <= size && need <= size - pos; }

uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
int32_t bei32(const uint8_t* p) { return int32_t(be32(p)); }
float bef32(const uint8_t* p) {
    uint32_t u = be32(p);
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}
Vec3 bevec(const uint8_t* p) { return v3(bef32(p), bef32(p + 4), bef32(p + 8)); }

// ---------------------------------------------------------------------------
// Tagged property list
// ---------------------------------------------------------------------------
struct RawTag {
    Name name;
    Name type;
    int32_t size = 0;
    int32_t index = 0;
    Name struct_name;
    size_t value = 0;   // offset in the body
    bool bool_value = false;
    bool has_bool = false;
    bool has_enum = false;
};

struct BodyTags {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t start = 0;   // first tag byte
    size_t end = 0;     // first native byte after the None terminator
    std::vector<RawTag> tags;
    // The full body when the package was loaded in stream mode: the cooked
    // native tail lives past the tagged prefix, so it is read on demand.
    std::vector<uint8_t> owned;
    bool ok = false;

    const RawTag* find(const char* n) const {
        const Name want = names().make(n);
        for (const RawTag& t : tags)
            if (t.name == want) return &t;
        return nullptr;
    }
};

bool known_tag_type(const Name& t) {
    static const char* const kTypes[] = {
        "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "ObjectProperty",
        "ClassProperty", "ComponentProperty", "NameProperty", "StrProperty", "StructProperty",
        "ArrayProperty", "MapProperty", "DelegateProperty", "InterfaceProperty"};
    for (const char* s : kTypes)
        if (t == names().make(s)) return true;
    return false;
}

bool parse_tags_at(const Package& pkg, const uint8_t* data, size_t size, size_t start,
                   std::vector<RawTag>* tags, size_t* end) {
    tags->clear();
    Reader r(data, size, pkg.summary().big_endian());
    if (start > size) return false;
    r.seek(start);
    bool terminated = false;
    for (int guard = 0; guard < 65536; ++guard) {
        if (!r.ok()) return false;
        const Name name = pkg.read_name(r);
        if (!r.ok()) return false;
        if (name.none() && name.number == 0) {
            terminated = true;
            *end = r.pos();
            break;
        }
        const Name type = pkg.read_name(r);
        if (!r.ok()) return false;
        if (!known_tag_type(type)) return false;
        const int32_t tsize = r.i32();
        const int32_t index = r.i32();
        if (!r.ok()) return false;
        RawTag t;
        t.name = name;
        t.type = type;
        t.size = tsize;
        t.index = index;
        if (type == names().make("StructProperty")) {
            t.struct_name = pkg.read_name(r);
            if (!r.ok()) return false;
        } else if (type == names().make("BoolProperty")) {
            t.bool_value = pkg.summary().read_bool_tag(r);
            t.has_bool = true;
            if (!r.ok()) return false;
        } else if (type == names().make("ByteProperty") && !pkg.summary().is_me()) {
            t.struct_name = pkg.read_name(r);  // enum name; unused here
            t.has_enum = true;
            if (!r.ok()) return false;
        }
        t.value = r.pos();
        if (tsize < 0 || !in_range(t.value, size_t(tsize), size)) return false;
        if (!r.ok()) return false;
        tags->push_back(t);
        r.skip(size_t(tsize));
        if (!r.ok()) return false;
    }
    return terminated;
}

// Finds the tagged list of an instance export: after the optional state frame
// and the NetIndex, allowing the 4/8/12/16-byte template record of subobjects.
bool parse_body_tags(const Package& pkg, size_t export_index, const Object* owner,
                     BodyTags* out, bool need_native_tail = true) {
    const auto& ex = pkg.exports()[export_index];
    Reader r;
    if (pkg.released()) {
        if (!pkg.retained_native_export_bytes(export_index)) {
            (void)pkg.peek_native_export(export_index, 1, out->owned);  // a test program stops at a second read
            return false;
        }
        if (!pkg.read_native_export(export_index, out->owned)) return false;
        r = Reader(out->owned.data(), out->owned.size(), pkg.summary().big_endian());
    } else {
        r = pkg.export_reader(export_index);
    }
    if (!r.ok() || r.size() == 0) return false;
    // A streamed package keeps only the tagged prefix of an instance body; the
    // cooked native tail (BSP nodes, UPolys, kDOP, collection matrices) is read
    // whole here, while the file is still open. Level packages are not released
    // for this reason (scenario.h).
    if (need_native_tail && r.loaded() < r.size()) {
        out->owned.resize(r.size());
        if (!pkg.read_range(uint64_t(ex.serial_offset), out->owned.data(), out->owned.size()))
            return false;
        r = Reader(out->owned.data(), out->owned.size(), pkg.summary().big_endian());
        if (!r.ok()) return false;
    }
    size_t base = 0;
    if (pkg.summary().has_state_frame(ex.object_flags)) {
        const int32_t node = r.i32();
        r.i32();  // StateNode
        r.u64();  // ProbeMask
        r.skip(pkg.summary().latent_bytes());
        const int32_t n = r.i32();
        if (!r.ok() || n < 0 || n > 4096) return false;
        r.skip(size_t(n) * 12);
        if (!r.ok()) return false;
        if (node != 0) r.skip(4);
    }
    r.i32();  // NetIndex
    if (!r.ok()) return false;
    base = r.pos();

    const bool subobject = ex.outer > 0;
    size_t best_end = 0;
    size_t best_start = base;
    size_t best_score = 0;
    std::vector<RawTag> best_tags;
    const size_t offsets[] = {0, 4, 8, 12, 16};
    const size_t count = subobject && !pkg.summary().is_me() ? 5 : 1;
    for (size_t k = 0; k < count; ++k) {
        const size_t start = base + offsets[k];
        if (start > r.loaded()) continue;
        std::vector<RawTag> tags;
        size_t end = 0;
        if (!parse_tags_at(pkg, r.data(), r.loaded(), start, &tags, &end)) continue;
        (void)owner;
        // A template record can leave a short bogus list before the real one;
        // prefer the list that reaches furthest while ending on None.
        const size_t score = tags.size() + (end > start ? 1 : 0);
        if (score > best_score) {
            best_score = score;
            best_end = end;
            best_start = start;
            best_tags = std::move(tags);
        }
    }
    if (best_score == 0) return false;
    out->data = r.data();
    out->size = r.loaded();
    out->start = best_start;
    out->end = best_end;
    out->tags = std::move(best_tags);
    out->ok = true;
    return true;
}

// ---------------------------------------------------------------------------
// Instance property helpers (the instancer has applied class defaults)
// ---------------------------------------------------------------------------
Property* find_prop(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

bool prop_bool(const Object* o, const Property* p, bool def) {
    return p && p->pk == PropKind::Bool && o && o->props ? bool_get(p, o->props + p->offset) : def;
}

bool prop_bool(Object* o, const char* name, bool def) {
    return prop_bool(o, find_prop(o, name), def);
}

float prop_float(Object* o, const char* name, float def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return def;
    float v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

Vec3 prop_vec(Object* o, const char* name, const Vec3& def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Struct || p->size() < 12 || !o->props) return def;
    Vec3 value;
    std::memcpy(&value, o->props + p->offset, sizeof value);
    return value;
}

Rot3 prop_rot(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    Rot3 r{0, 0, 0};
    if (!p || p->pk != PropKind::Struct || p->size() < 12 || !o->props) return r;
    const uint8_t* v = o->props + p->offset;
    std::memcpy(&r.pitch, v, 4);
    std::memcpy(&r.yaw, v + 4, 4);
    std::memcpy(&r.roll, v + 8, 4);
    return r;
}

Object* prop_object(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component) || !o->props)
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

// Linker::link_struct aligns array properties and the stride of containing
// structs to pointer alignment. Keep the live descriptor across callbacks.
const ScriptArray* array_field(const void* storage) {
    assert(uintptr_t(storage) % alignof(ScriptArray) == 0);
    return static_cast<const ScriptArray*>(storage);
}

const ScriptArray* prop_array(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return nullptr;
    return array_field(o->props + p->offset);
}

bool class_named(const Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const Name want = names().make(name);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}

bool package_export_less(const Object* a, const Object* b) {
    if (!a || !b) return !a && b;
    if (a->package != b->package)
        return (a->package ? a->package->name() : "") < (b->package ? b->package->name() : "");
    return a->export_index < b->export_index;
}

bool is_in_levels(const Object* o, const std::unordered_set<std::string>& levels) {
    return o && o->package && levels.count(o->package->name()) != 0;
}

// Actor transform = DrawScale * DrawScale3D * rotation, then translation.
struct InstanceTransform {
    float m[16];
    Vec3 scale{1, 1, 1};

    InstanceTransform() {
        std::memset(m, 0, sizeof m);
        m[0] = m[5] = m[10] = m[15] = 1.0f;
    }
};

InstanceTransform actor_transform(Vec3 loc, Rot3 rot, float ds, Vec3 ds3, Vec3 pivot) {
    InstanceTransform t;
    t.scale = v3(ds * ds3.x, ds * ds3.y, ds * ds3.z);
    float x[3], y[3], z[3];
    rot_axes(rot.pitch, rot.yaw, rot.roll, x, y, z);
    t.m[0] = x[0]; t.m[1] = x[1]; t.m[2] = x[2]; t.m[3] = 0;
    t.m[4] = y[0]; t.m[5] = y[1]; t.m[6] = y[2]; t.m[7] = 0;
    t.m[8] = z[0]; t.m[9] = z[1]; t.m[10] = z[2]; t.m[11] = 0;
    t.m[12] = loc.x; t.m[13] = loc.y; t.m[14] = loc.z; t.m[15] = 1;
    // GOG 41238 0x00b5f1f0. Subtract the local pivot before scaling
    // and rotating. Keep the unshifted basis for transforming normals.
    if (pivot.x != 0.f || pivot.y != 0.f || pivot.z != 0.f) {
        const auto origin = transform_collision_point<4>(t.m, t.scale, {-pivot.x, -pivot.y, -pivot.z});
        t.m[12] = origin.x;
        t.m[13] = origin.y;
        t.m[14] = origin.z;
    }
    return t;
}

InstanceTransform actor_transform(Object* actor, bool use_pivot = true) {
    if (!actor) return {};
    const Vec3 loc = prop_vec(actor, "Location", v3(0, 0, 0));
    const Rot3 rot = prop_rot(actor, "Rotation");
    const float ds = prop_float(actor, "DrawScale", 1.0f);
    const Vec3 ds3 = prop_vec(actor, "DrawScale3D", v3(1, 1, 1));
    return actor_transform(loc, rot, ds, ds3, use_pivot ? prop_vec(actor, "PrePivot", {}) : Vec3{});
}

bool collection_has_extra_relative_transform(Object* component) {
    // Scale3D already participated in collection placements before full
    // relative transforms were supported.
    const Rot3 rotation = prop_rot(component, "Rotation");
    const Vec3 translation = prop_vec(component, "Translation", {});
    return prop_float(component, "Scale", 1.f) != 1.f ||
           rotation.pitch || rotation.yaw || rotation.roll ||
           translation.x != 0.f || translation.y != 0.f || translation.z != 0.f;
}

void transform_point(const float* m, const Vec3& scale, const Vec3& p, Vec3* out) {
    *out = transform_collision_point<4>(m, scale, p);
}

// ---------------------------------------------------------------------------
// Bulk array: [ElementSize][Count][bytes]
// ---------------------------------------------------------------------------
struct Bulk {
    int32_t elem_size = 0;
    int32_t count = 0;
    size_t data = 0;
    size_t end = 0;
};

bool read_bulk(const uint8_t* d, size_t n, size_t pos, Bulk* b, bool big_endian = true) {
    if (!in_range(pos, 8, n)) return false;
    Reader header(d + pos, 8, big_endian);
    b->elem_size = header.i32();
    b->count = header.i32();
    b->data = pos + 8;
    if (b->elem_size <= 0 || b->count < 0) return false;
    const uint64_t bytes = uint64_t(b->elem_size) * uint64_t(b->count);
    if (bytes > n || b->data > n || bytes > size_t(n - b->data)) return false;
    b->end = b->data + size_t(bytes);
    return true;
}

// ---------------------------------------------------------------------------
// Collision source parsing
// ---------------------------------------------------------------------------

// Heights of the nodes that divide the leaves of a kDOP tree (alc3::Triangle). A node holds its box, whether it is a leaf, then
// its two children, or how many triangles and the first of them. False when the leaves are not in the order of the triangles.
bool read_kdop_splits(Reader& r, size_t at, uint32_t nodes, uint32_t triangles, std::vector<uint8_t>* out) {
    out->assign(triangles, 0);
    uint32_t next = 0, visited = 0;
    const std::function<int(uint32_t)> height = [&](uint32_t i) -> int {
        if (i >= nodes || visited++ >= nodes) return -1;
        r.seek(at + size_t(i) * 32 + 24);
        const auto is_leaf = r.u32();
        const uint32_t a = r.u16(), b = r.u16();
        if (is_leaf) {
            if (!a || a > alc3::kKdopLeaf || b != next || a > triangles - next) return -1;
            next += a;
            return 0;
        }
        const int left = height(a);
        const uint32_t middle = next;
        const int right = left < 0 ? -1 : height(b);
        const int own = 1 + std::max(left, right);
        if (right < 0 || own > int(alc3::kMostSplit)) return -1;
        (*out)[middle] = uint8_t(own);
        return own;
    };
    if (!triangles) return true;
    return height(0) >= 0 && next == triangles && r.ok();
}

// Both cooks use the first LOD0 position stream for the kDOP triangles.
bool parse_pc_collision(Linker& lk, Package& pkg, const BodyTags& tags, MeshData* out,
                        bool material_only) {
    const auto* data = tags.data;
    const size_t n = tags.size;
    Bulk nodes, triangles;
    if (!in_range(tags.end, 32, n) ||
        !read_bulk(data, n, tags.end + 32, &nodes, false) || nodes.elem_size != 32 ||
        !read_bulk(data, n, nodes.end, &triangles, false) || triangles.elem_size != 8)
        return false;
    Reader r(data, n, false);
    r.seek(tags.end + 28);
    const auto body = r.i32();
    out->body_setup = lk.resolve(&pkg, body);
    if (body && !out->body_setup) return false;
    r.seek(triangles.end);
    if (r.i32() != 16) return false;
    const auto lod_start = r.pos();
    r.skip(20);
    if (r.u32()) out->first_material = r.i32();
    if (!r.ok() || material_only) return r.ok();

    RenderMesh lod;
    if (!read_static_mesh_lod0(data, n, lod_start, &pkg, &lk, &lod, nullptr)) return false;
    r.seek(lod_start + 20);
    const uint32_t elements = r.u32();
    if (elements != lod.sections.size() || elements > alc3::MeshMaterials::kMost) return false;
    out->materials = {0, body, int32_t(elements)};
    for (uint32_t i = 0; i < elements; ++i) {
        out->materials.push_back(r.i32());
        r.skip(32);
        const uint32_t fragments = r.u32();
        if (!r.ok() || fragments > r.remaining() / 8) return false;
        r.skip(size_t(fragments) * 8);
    }
    out->verts.reserve(lod.vertices.size());
    for (const auto& v : lod.vertices) out->verts.push_back(v.pos);
    std::vector<uint8_t> splits;
    if (!read_kdop_splits(r, nodes.data, uint32_t(nodes.count), uint32_t(triangles.count), &splits)) return false;
    out->tris.reserve(size_t(triangles.count));
    r.seek(triangles.data);
    for (int32_t i = 0; i < triangles.count; ++i) {
        const auto a = r.u16(), b = r.u16(), c = r.u16(), section = r.u16();
        if (a >= out->verts.size() || b >= out->verts.size() || c >= out->verts.size() ||
            section >= lod.sections.size()) return false;
        out->tris.push_back({a, b, c, CollisionSource::StaticMesh, uint8_t(section), splits[size_t(i)]});
    }
    return r.ok();
}

// Reads a UStaticMesh body and keeps the kDOP triangles, LOD0 positions and
// the simple-collision primitives.
bool parse_console_collision(Linker& lk, Package& pkg, const BodyTags& tags, MeshData* out,
                             bool material_only) {
    const uint8_t* d = tags.data;
    const size_t n = tags.size;
    size_t p = tags.end;
    if (!in_range(p, 28, n)) return false;
    p += 28;  // FBoxSphereBounds
    if (!in_range(p, 4, n)) return false;
    const int32_t body_idx = bei32(d + p);
    p += 4;
    out->body_setup = lk.resolve(&pkg, body_idx);
    Bulk kdop_nodes, kdop_tris;
    if (!read_bulk(d, n, p, &kdop_nodes)) return false;
    p = kdop_nodes.end;
    if (!read_bulk(d, n, p, &kdop_tris)) return false;
    p = kdop_tris.end;
    if (!in_range(p, 8, n)) return false;
    const int32_t internal_version = bei32(d + p);  // 18 in this build
    p += 4;
    const int32_t lod_count = bei32(d + p);
    p += 4;
    (void)internal_version;
    if (lod_count < 1) return false;

    // LOD0 begins with FByteBulkData, then sections and the vertex stream.
    if (!in_range(p, 16, n)) return false;
    const int32_t bulk_size = bei32(d + p + 8);
    const int32_t bulk_offset = bei32(d + p + 12);
    p += 16;
    if (bulk_size > 0 && size_t(bulk_offset) == p) {
        if (!in_range(p, size_t(bulk_size), n)) return false;
        p += size_t(bulk_size);
    }
    if (!in_range(p, 4, n)) return false;
    const int32_t section_count = bei32(d + p);
    p += 4;
    if (section_count < 0 || section_count > 4096) return false;
    if (section_count && in_range(p, 4, n)) out->first_material = bei32(d + p);
    if (material_only) return true;
    for (int32_t s = 0; s < section_count; ++s) {
        if (!in_range(p, 9 * 4, n)) return false;
        p += 9 * 4;
        if (!skip_mesh_section_tail(d, n, p)) return false;
    }
    if (!in_range(p, 8, n)) return false;
    p += 8;  // VertexSize, NumVerts
    Bulk verts;
    if (!read_bulk(d, n, p, &verts)) return false;
    if (verts.elem_size < 12) return false;
    out->verts.reserve(size_t(verts.count));
    for (int32_t i = 0; i < verts.count; ++i) {
        const uint8_t* v = d + verts.data + size_t(i) * size_t(verts.elem_size);
        out->verts.push_back(bevec(v));
    }

    // kDOP uses the full unsigned LOD0 index range on both console cooks.
    const int32_t kdop_elem = kdop_tris.elem_size;
    const int32_t kdop_count = kdop_tris.count;
    if (kdop_elem >= 8) {
        out->tris.reserve(size_t(kdop_count));
        for (int32_t i = 0; i < kdop_count; ++i) {
            const uint8_t* t = d + kdop_tris.data + size_t(i) * size_t(kdop_elem);
            const uint16_t a = uint16_t((uint16_t(t[0]) << 8) | t[1]);
            const uint16_t b = uint16_t((uint16_t(t[2]) << 8) | t[3]);
            const uint16_t c = uint16_t((uint16_t(t[4]) << 8) | t[5]);
            if (size_t(a) >= out->verts.size() || size_t(b) >= out->verts.size() ||
                size_t(c) >= out->verts.size())
                continue;
            MeshData::PrimTri tri;
            tri.a = a; tri.b = b; tri.c = c;
            tri.source = CollisionSource::StaticMesh;
            out->tris.push_back(tri);
        }
    }

    return true;
}

bool parse_static_mesh(Linker& lk, Object* mesh, MeshData* out, bool cache_bounds = false, bool material_only = false) {
    if (!mesh || !mesh->package || mesh->export_index < 0) return false;
    Package& pkg = *mesh->package;
    BodyTags tags;
    if (!parse_body_tags(pkg, size_t(mesh->export_index), mesh, &tags) ||
        !in_range(tags.end, 28, tags.size)) return false;
    if (cache_bounds) CollisionAssetCache::seed_bounds(pkg, size_t(mesh->export_index), tags.data + tags.end);
    // sub_82740C68 defaults all three native BOOL properties to one, sub_8273FD08 registers line/box/rigid at offsets
    // 196/200/204. PC: the same defaults at 0x00be3dda.
    const RawTag* line = tags.find("UseSimpleLineCollision");
    const RawTag* box = tags.find("UseSimpleBoxCollision");
    out->simple_line = !line || !line->has_bool || line->bool_value;
    out->simple_box = !box || !box->has_bool || box->bool_value;
    const bool ok = pkg.summary().is_me() ? parse_pc_collision(lk, pkg, tags, out, material_only)
                                          : parse_console_collision(lk, pkg, tags, out, material_only);
    if (!out->materials.empty()) out->materials[0] = mesh->export_index;
    if (!ok || material_only) return ok;

    // Simple collision: KAggregateGeom lives on RB_BodySetup and the instancer
    // has already decoded its struct binary into property storage.
    if (out->body_setup && out->body_setup->props && out->body_setup->cls) {
        Property* agg = find_prop(out->body_setup, "AggGeom");
        Struct* agg_struct = agg ? prop_struct_type(agg) : nullptr;
        if (agg && agg_struct) {
            uint8_t* agg_data = out->body_setup->props + agg->offset;
            auto array_of = [&](const char* name) -> const ScriptArray* {
                for (Property* q : agg_struct->all_props)
                    if (q->name == names().make(name) && q->pk == PropKind::Array)
                        return array_field(agg_data + q->offset);
                return nullptr;
            };
            auto element_struct = [&](const char* name) -> Struct* {
                for (Property* q : agg_struct->all_props)
                    if (q->name == names().make(name) && q->pk == PropKind::Array) {
                        Property* inner = prop_inner(q);
                        return inner ? prop_struct_type(inner) : nullptr;
                    }
                return nullptr;
            };
            auto array_prop = [&](Struct* es, const char* name) -> Property* {
                if (!es) return nullptr;
                for (Property* q : es->all_props)
                    if (q->name == names().make(name) && q->pk == PropKind::Array) return q;
                return nullptr;
            };
            const ScriptArray* convex = array_of("ConvexElems");
            Property* convex_inner = nullptr;
            Struct* convex_struct = nullptr;
            for (Property* q : agg_struct->all_props)
                if (q->name == names().make("ConvexElems") && q->pk == PropKind::Array) {
                    convex_inner = prop_inner(q);
                    convex_struct = convex_inner ? prop_struct_type(convex_inner) : nullptr;
                }
            if (convex && convex_struct && convex_inner && convex->data) {
                const int32_t stride = convex_inner->elem_size;
                for (int32_t i = 0; i < convex->num && stride > 0; ++i) {
                    uint8_t* e = reinterpret_cast<uint8_t*>(convex->data) + size_t(i) * size_t(stride);
                    Property* vp = array_prop(convex_struct, "VertexData");
                    Property* fp = array_prop(convex_struct, "FaceTriData");
                    if (!vp || !fp) break;
                    auto* va = array_field(e + vp->offset);
                    auto* fa = array_field(e + fp->offset);
                    if (!va->data || !fa->data || va->num <= 0 || fa->num < 3) continue;
                    Property* vi = prop_inner(vp);
                    Property* fi = prop_inner(fp);
                    const int32_t vs = vi ? vi->elem_size : 12;
                    const int32_t fs = fi ? fi->elem_size : 4;
                    if (vs < 12 || fs != 4) continue;
                    out->convex_hulls++;
                    const int32_t vbase = int32_t(out->prim_verts.size());
                    const uint8_t* vdata = reinterpret_cast<const uint8_t*>(va->data);
                    for (int32_t k = 0; k < va->num; ++k) {
                        float f[3] = {0, 0, 0};
                        std::memcpy(f, vdata + size_t(k) * size_t(vs), sizeof f);
                        out->prim_verts.push_back(v3(f[0], f[1], f[2]));
                    }
                    for (int32_t k = 0; k + 2 < fa->num; k += 3) {
                        int32_t indices[3];
                        std::memcpy(indices, static_cast<const uint8_t*>(fa->data) + size_t(k) * size_t(fs), sizeof indices);
                        const auto [ia, ib, ic] = indices;
                        if (ia < 0 || ib < 0 || ic < 0 || ia >= va->num || ib >= va->num ||
                            ic >= va->num)
                            continue;
                        MeshData::PrimTri t;
                        t.a = vbase + ia; t.b = vbase + ib; t.c = vbase + ic;
                        t.source = CollisionSource::Convex;
                        out->prims.push_back(t);
                    }
                }
            }
            // BoxElems: TM matrix, X/Y/Z side lengths.
            const ScriptArray* boxes = array_of("BoxElems");
            Struct* box_struct = element_struct("BoxElems");
            Property* box_inner = nullptr;
            for (Property* q : agg_struct->all_props)
                if (q->name == names().make("BoxElems") && q->pk == PropKind::Array)
                    box_inner = prop_inner(q);
            if (boxes && box_struct && box_inner && boxes->data && box_inner->elem_size > 0) {
                const int32_t stride = box_inner->elem_size;
                for (int32_t i = 0; i < boxes->num; ++i) {
                    uint8_t* e = reinterpret_cast<uint8_t*>(boxes->data) +
                                 size_t(i) * size_t(stride);
                    Property* tm = nullptr;
                    Property* px = nullptr;
                    Property* py = nullptr;
                    Property* pz = nullptr;
                    for (Property* q : box_struct->all_props) {
                        if (q->name == names().make("TM")) tm = q;
                        else if (q->name == names().make("X")) px = q;
                        else if (q->name == names().make("Y")) py = q;
                        else if (q->name == names().make("Z")) pz = q;
                    }
                    if (!tm || !px || !py || !pz) continue;
                    float x, y, z;
                    std::memcpy(&x, e + px->offset, 4);
                    std::memcpy(&y, e + py->offset, 4);
                    std::memcpy(&z, e + pz->offset, 4);
                    float m[15];  // through TM[3][2], the last component of the translation
                    std::memcpy(m, e + tm->offset, sizeof m);
                    const Vec3 center = v3(m[12], m[13], m[14]);
                    const Vec3 half = v3(std::fabs(x) * 0.5f, std::fabs(y) * 0.5f,
                                         std::fabs(z) * 0.5f);
                    // Box vertices are emitted as mesh-local triangles; the
                    // caller applies the instance transform. Encode them by
                    // appending to a temporary primitive list with the box
                    // transform baked in.
                    const Vec3 axes[3] = {v3(m[0], m[1], m[2]), v3(m[4], m[5], m[6]),
                                          v3(m[8], m[9], m[10])};
                    // The face indices below follow the perimeter on each
                    // Z plane. Binary corner order instead joins opposite
                    // corners and creates two walls through the box centre.
                    // Preserve the established non-PC collision caches.
                    constexpr int perimeter[8] = {0, 1, 3, 2, 4, 5, 7, 6};
                    const bool me_box = pkg.summary().is_me();
                    Vec3 corner[8];
                    for (int c = 0; c < 8; ++c) {
                        const int bits = me_box ? perimeter[c] : c;
                        const float sx = (bits & 1) ? 1.0f : -1.0f;
                        const float sy = (bits & 2) ? 1.0f : -1.0f;
                        const float sz = (bits & 4) ? 1.0f : -1.0f;
                        corner[c] = add(center, add(add(mul(axes[0], sx * half.x),
                                                        mul(axes[1], sy * half.y)),
                                                    mul(axes[2], sz * half.z)));
                    }
                    const int faces[12][3] = {{0,2,1},{0,3,2},{4,5,6},{4,6,7},{0,1,5},{0,5,4},
                                              {3,7,6},{3,6,2},{0,4,7},{0,7,3},{1,2,6},{1,6,5}};
                    const int32_t base = int32_t(out->prim_verts.size());
                    for (int c = 0; c < 8; ++c) out->prim_verts.push_back(corner[c]);
                    for (const auto& f : faces) {
                        MeshData::PrimTri t;
                        t.a = base + f[0]; t.b = base + f[1]; t.c = base + f[2];
                        t.source = CollisionSource::Box;
                        out->prims.push_back(t);
                    }
                    out->boxes++;
                }
            }
            const ScriptArray* spheres = array_of("SphereElems");
            Struct* sphere_struct = element_struct("SphereElems");
            Property* sphere_inner = nullptr;
            for (Property* q : agg_struct->all_props)
                if (q->name == names().make("SphereElems") && q->pk == PropKind::Array)
                    sphere_inner = prop_inner(q);
            if (spheres && sphere_struct && sphere_inner && spheres->data &&
                sphere_inner->elem_size > 0) {
                const int32_t stride = sphere_inner->elem_size;
                for (int32_t i = 0; i < spheres->num; ++i) {
                    uint8_t* e = reinterpret_cast<uint8_t*>(spheres->data) +
                                 size_t(i) * size_t(stride);
                    Property* tm = nullptr;
                    Property* pr = nullptr;
                    for (Property* q : sphere_struct->all_props) {
                        if (q->name == names().make("TM")) tm = q;
                        else if (q->name == names().make("Radius") ||
                                 q->name == names().make("SphereRadius") ||
                                 q->name == names().make("SphereRadius")) pr = q;
                    }
                    if (!tm || !pr) continue;
                    float radius;
                    std::memcpy(&radius, e + pr->offset, 4);
                    float m[15];  // through TM[3][2], the last component of the translation
                    std::memcpy(m, e + tm->offset, sizeof m);
                    const Vec3 center = v3(m[12], m[13], m[14]);
                    const Vec3 axes[3] = {v3(m[0], m[1], m[2]), v3(m[4], m[5], m[6]),
                                          v3(m[8], m[9], m[10])};
                    const Vec3 dirs[6] = {mul(axes[0], radius), mul(axes[0], -radius),
                                          mul(axes[1], radius), mul(axes[1], -radius),
                                          mul(axes[2], radius), mul(axes[2], -radius)};
                    const int32_t base = int32_t(out->prim_verts.size());
                    for (const Vec3& dir : dirs) out->prim_verts.push_back(add(center, dir));
                    const int faces[8][3] = {{0,2,4},{2,1,4},{1,3,4},{3,0,4},
                                             {2,0,5},{1,2,5},{3,1,5},{0,3,5}};
                    for (const auto& f : faces) {
                        MeshData::PrimTri t;
                        t.a = base + f[0]; t.b = base + f[1]; t.c = base + f[2];
                        t.source = CollisionSource::Sphere;
                        out->prims.push_back(t);
                    }
                    out->spheres++;
                }
            }
            if (const ScriptArray* sphyls = array_of("SphylElems")) out->sphyls = size_t(sphyls->num);
        }
    }
    out->ok = true;
    return true;
}

// The triangles that parse_static_mesh made of the sides of each hull, from number `first` of the mesh on.
bool number_sides(const std::vector<alc3::LocalTriangle>& triangles, size_t first, bool turned,
                  std::vector<alc3::LocalHull>* hulls) {
    for (auto& hull : *hulls) for (const auto& side : hull.sides) {
        if (first >= triangles.size()) return false;
        const auto& t = triangles[first];
        const Vec3 corners[3] = {hull.points[size_t(side[0])], hull.points[size_t(side[turned ? 2 : 1])],
                                 hull.points[size_t(side[turned ? 1 : 2])]};
        if (t.source != hull.source || std::memcmp(corners, t.p, sizeof corners)) return false;
        hull.triangles.push_back(uint32_t(first++));
    }
    for (auto& hull : *hulls) {
        if (hull.source != CollisionSource::Box) continue;
        for (int side = 0; side < 12; ++side, ++first) {
            if (first >= triangles.size() || triangles[first].source != CollisionSource::Box) return false;
            hull.triangles.push_back(uint32_t(first));
        }
    }
    return first == triangles.size() || (triangles[first].source != CollisionSource::Convex && triangles[first].source != CollisionSource::Box);
}

// The triangles of a brush come from its polygons, its hulls from the package. A triangle belongs to the hull that has
// it on a side.
void share_sides(const std::vector<alc3::LocalTriangle>& triangles, std::vector<alc3::LocalHull>* hulls) {
    std::vector<bool> taken(triangles.size());
    for (auto& hull : *hulls) {
        std::vector<std::pair<Vec3, float>> planes;  // out of the hull
        for (const Vec3& n : hull.faces) for (const float sign : {1.f, -1.f}) {
            const Vec3 out = mul(normalize(n), sign);
            float w = -INFINITY;
            for (const Vec3& p : hull.points) w = std::max(w, dot(out, p));
            planes.push_back({out, w});
        }
        for (size_t t = 0; t < triangles.size(); ++t) {
            if (taken[t]) continue;
            const auto& p = triangles[t].p;
            const Vec3 middle = mul(add(add(p[0], p[1]), p[2]), 1.f / 3.f);
            bool within = true, side = false;
            for (const auto& [out, w] : planes) {
                within &= dot(out, middle) < w + .5f;
                side |= std::fabs(dot(out, p[0]) - w) < .5f && std::fabs(dot(out, p[1]) - w) < .5f && std::fabs(dot(out, p[2]) - w) < .5f;
            }
            if (!within || !side) continue;
            taken[t] = true;
            hull.triangles.push_back(uint32_t(t));
        }
    }
}

bool parse_polys(Linker&, Object* polys, Object* actor, CollisionGeometry* geom,
                 CollisionStats* stats, size_t* bad, const InstanceTransform& tr,
                 Object* component = nullptr, alc3::Cook* cook = nullptr) {
    if (!polys || !polys->package || polys->export_index < 0) return false;
    Package& pkg = *polys->package;
    BodyTags tags;
    if (!parse_body_tags(pkg, size_t(polys->export_index), polys, &tags)) {
        ++*bad;
        return false;
    }
    const uint8_t* d = tags.data;
    const size_t n = tags.size;
    size_t p = tags.end;
    if (!in_range(p, 12, n)) return false;
    const bool pc = pkg.summary().is_me();
    auto vector_at = [&](const uint8_t* at) {
        Reader v(at, 12, !pc);
        return Vec3{v.f32(), v.f32(), v.f32()};
    };
    const int32_t count = Reader(d + p, 4, !pc).i32();
    p += 12;  // Num, Max, ElementOwner
    if (count < 0 || count > 100000) return false;
    size_t added = 0;
    const size_t first = geom->triangle_count();
    std::vector<alc3::LocalTriangle> local;
    int32_t parsed = 0;
    for (; parsed < count; ++parsed) {
        if (!in_range(p, 48 + 4, n)) break;
        const size_t poly_start = p;
        const Vec3 normal = vector_at(d + poly_start + 12);
        p += 48;  // Base, Normal, TextureU, TextureV
        const int32_t nv = Reader(d + p, 4, !pc).i32();
        p += 4;
        if (nv < 3 || nv > 4096 || !in_range(p, size_t(nv) * 12, n)) break;
        const uint8_t* verts = d + p;
        p += size_t(nv) * 12;
        const size_t tail = pc ? 36 : 80;
        if (!in_range(p, tail, n)) break;
        p += tail;
        // PolyFlags PF_Invisible/PF_Hidden do not remove collision: brushes in
        // this level are intentionally invisible blocker volumes.
        std::vector<Vec3> world;
        world.reserve(size_t(nv));
        for (int32_t k = 0; k < nv; ++k) {
            Vec3 w;
            transform_point(tr.m, tr.scale, vector_at(verts + size_t(k) * 12), &w);
            world.push_back(w);
        }
        const Vec3 wn = normalize(v3(normal.x * tr.m[0] + normal.y * tr.m[4] + normal.z * tr.m[8],
                                     normal.x * tr.m[1] + normal.y * tr.m[5] + normal.z * tr.m[9],
                                     normal.x * tr.m[2] + normal.y * tr.m[6] + normal.z * tr.m[10]));
        for (int32_t k = 1; k + 1 < nv; ++k) {
            Vec3 a = world[0], b = world[size_t(k)], c = world[size_t(k + 1)];
            Vec3 nrm = normalize(cross(sub(b, a), sub(c, a)));
            const bool swap = dot(nrm, wn) < 0;
            if (swap) std::swap(b, c);
            const size_t before = geom->triangle_count();
            geom->add_triangle(a, b, c, actor, component, CollisionSource::Brush, true, true);
            if (cook) {
                const auto corner = [&](int32_t i) { return vector_at(verts + size_t(i) * 12); };
                local.push_back({{corner(0), corner(swap ? k + 1 : k), corner(swap ? k : k + 1)}, CollisionSource::Brush});
            }
            if (geom->triangle_count() != before) ++added;
        }
    }
    if (pc && (parsed != count || p != n)) { ++*bad; return false; }
    stats->brush_triangles += added;
    // In the space of the brush, for the hulls. A brush that lost a triangle is baked in the world, without them.
    if (cook && added) {
        alc3::Placement placed{uint32_t(first), uint32_t(added), UINT32_MAX, {}, tr.scale};
        for (int row = 0; row < 4; ++row) std::copy_n(tr.m + row * 4, 3, placed.matrix + row * 3);
        if (added == local.size() && added <= alc3::kMeshLimit) {
            std::vector<alc3::LocalHull> hulls;
            if (!alc3::read_hulls(component, "BrushAggGeom", CollisionSource::Brush, &hulls)) hulls.clear();
            if (hulls.empty()) ++cook->solids.placements_without_hulls;
            share_sides(local, &hulls);
            placed.local_mesh = uint32_t(cook->meshes.size());
            cook->meshes.push_back(std::move(local));
            cook->hulls.resize(cook->meshes.size());
            cook->hulls.back() = std::move(hulls);
        }
        cook->placements.push_back(placed);
    }
    return true;
}

// The tree of a level as the box and the ray of the PC walk it. `ids`: of each node, its triangles in the level.
bool cook_bsp(const BspTree& tree, const std::vector<uint32_t>& ids, alc3::SolidsInput* out) {
    if (!out->nodes.empty() || tree.nodes.size() > INT16_MAX || ids.size() != tree.nodes.size()) return false;
    const auto material = [&](int32_t surface) {  // its place in the list, each reference once
        auto& list = out->materials;
        const int32_t reference = tree.materials[size_t(surface)];
        const auto at = std::find(list.begin(), list.end(), reference);
        const size_t place = size_t(at - list.begin());
        if (at == list.end()) list.push_back(reference);
        return place;
    };
    out->root_outside = tree.root_outside;
    std::unordered_map<int32_t, int16_t> leaf_at;
    const auto& numbers = tree.leaf_hulls;
    for (size_t i = 0; i < numbers.size();) {
        alc3::BspLeaf leaf{{}, uint32_t(out->planes.size()), 0};
        const size_t start = i;
        for (; i < numbers.size() && numbers[i] != -1; ++i) {
            const uint32_t node = uint32_t(numbers[i]) & 0xbfffffff;
            if (node >= tree.nodes.size()) return false;
            out->planes.push_back(uint16_t(node | (uint32_t(numbers[i]) & 0x40000000 ? alc3::kTurned : 0)));
        }
        leaf.count = uint32_t(i - start);
        if (!leaf.count || numbers.size() - i < 7 || out->leaves.size() >= INT16_MAX) return false;
        std::memcpy(&leaf.box, &numbers[i + 1], sizeof leaf.box);
        i += 7;
        leaf_at.emplace(int32_t(start), int16_t(out->leaves.size()));
        out->leaves.push_back(leaf);
    }
    for (size_t i = 0; i < tree.nodes.size(); ++i) {
        const auto& node = tree.nodes[i];
        const auto leaf = leaf_at.find(node.leaf);
        if ((node.leaf >= 0 && leaf == leaf_at.end()) || node.surface < 0 || size_t(node.surface) >= tree.materials.size()) return false;
        for (const int32_t to : {node.back, node.front, node.coplanar})
            if (to < -1 || to >= int32_t(tree.nodes.size())) return false;
        const size_t wears = material(node.surface);
        if (wears > UINT16_MAX) return false;
        out->nodes.push_back({{node.normal, node.w}, {int16_t(node.back), int16_t(node.front)}, int16_t(node.coplanar),
                              node.leaf >= 0 ? leaf->second : int16_t(-1), ids[i], uint16_t(wears),
                              node.vertices, node.flags});
    }
    return true;
}

bool parse_bsp(Linker& lk, Object* model, CollisionGeometry* geom, CollisionStats* stats,
               size_t* bad, alc3::Cook* cook = nullptr) {
    (void)lk;
    if (!model || !model->package || model->export_index < 0) return false;
    Package& pkg = *model->package;
    if (pkg.summary().is_me()) {
        BspMesh bsp;
        if (!load_bsp(lk, model, &bsp, nullptr, BspUse::Collision)) { ++*bad; return false; }
        const auto before = geom->triangle_count();
        std::vector<uint32_t> ids(bsp.nodes);
        for (const auto& draw : bsp.draws) {
            size_t i = draw.first_index;
            const auto first = geom->triangle_count();
            for (; i < draw.first_index + draw.index_count; i += 3) {
            auto position = [&](size_t k) { return bsp.vertices[bsp.indices[i + k]].pos; };
            geom->add_triangle(position(0), position(1), position(2), model->outer, nullptr,
                               CollisionSource::Bsp, true, true);
            }
            ids[size_t(draw.node)] = uint32_t(first | (geom->triangle_count() - first) << 24);
        }
        BspTree tree;
        if (cook && (!load_me_bsp_tree(lk, model, &tree, nullptr) || !cook_bsp(tree, ids, &cook->solids))) {
            ++*bad;
            return false;
        }
        stats->bsp_triangles += geom->triangle_count() - before;
        ++stats->bsp_models;
        return true;
    }
    BodyTags tags;
    if (!parse_body_tags(pkg, size_t(model->export_index), model, &tags)) {
        ++*bad;
        return false;
    }
    const uint8_t* d = tags.data;
    const size_t n = tags.size;
    size_t p = tags.end;
    if (!in_range(p, 28, n)) return false;
    p += 28;  // FBoxSphereBounds
    Bulk vectors, points, nodes;
    if (!read_bulk(d, n, p, &vectors)) return false;
    p = vectors.end;
    if (!read_bulk(d, n, p, &points)) return false;
    p = points.end;
    if (!read_bulk(d, n, p, &nodes)) return false;
    p = nodes.end;
    if (nodes.elem_size != 64 || points.elem_size != 12) {
        ++*bad;
        return false;
    }
    // UModel::Serialize: Vectors, Points, Nodes, then one object ref (the
    // model's Polys pointer; self in the persistent level), Surfs, Verts.
    if (!in_range(p, 4, n)) return false;
    p += 4;
    if (!in_range(p, 4, n)) return false;
    const int32_t surf_count = bei32(d + p);
    p += 4;
    if (surf_count < 0 || size_t(surf_count) * 60 > n - p) return false;
    p += size_t(surf_count) * 60;
    Bulk verts;
    if (!read_bulk(d, n, p, &verts)) return false;
    if (verts.elem_size < 8) return false;

    std::vector<Vec3> pts;
    pts.reserve(size_t(points.count));
    for (int32_t i = 0; i < points.count; ++i)
        pts.push_back(bevec(d + points.data + size_t(i) * size_t(points.elem_size)));

    size_t added = 0;
    for (int32_t i = 0; i < nodes.count; ++i) {
        const uint8_t* node = d + nodes.data + size_t(i) * 64;
        const Vec3 plane = bevec(node);
        const int32_t iVertPool = bei32(node + 16);
        const int32_t num_vertices = node[54];
        if (num_vertices < 3) continue;
        if (iVertPool < 0 || size_t(iVertPool) + size_t(num_vertices) > size_t(verts.count))
            continue;
        std::vector<Vec3> poly;
        poly.reserve(size_t(num_vertices));
        bool valid = true;
        for (int32_t k = 0; k < num_vertices; ++k) {
            const uint8_t* v = d + verts.data + size_t(iVertPool + k) * size_t(verts.elem_size);
            const int32_t pv = bei32(v);
            if (pv < 0 || size_t(pv) >= pts.size()) {
                valid = false;
                break;
            }
            poly.push_back(pts[size_t(pv)]);
        }
        if (!valid) continue;
        for (size_t k = 1; k + 1 < poly.size(); ++k) {
            Vec3 a = poly[0], b = poly[k], c = poly[k + 1];
            Vec3 nrm = normalize(cross(sub(b, a), sub(c, a)));
            if (dot(nrm, plane) < 0) std::swap(b, c);
            const size_t before = geom->triangle_count();
            geom->add_triangle(a, b, c, model->outer, nullptr, CollisionSource::Bsp, true, true);
            if (geom->triangle_count() != before) ++added;
        }
    }
    stats->bsp_triangles += added;
    ++stats->bsp_models;
    return true;
}

}  // namespace

bool alc3::read_hulls(const Object* holder, const char* property, CollisionSource source, std::vector<LocalHull>* out) {
    out->clear();
    const Property* aggregate = holder && holder->cls && holder->props ? find_prop(const_cast<Object*>(holder), property) : nullptr;
    const auto member = [](const Property* in, const char* name) -> const Property* {
        const Struct* type = in ? prop_struct_type(in) : nullptr;
        if (type) for (const Property* p : type->all_props) if (p->name == names().make(name)) return p;
        return nullptr;
    };
    const Property* list = member(aggregate, "ConvexElems");
    const Property* element = list && list->pk == PropKind::Array ? prop_inner(list) : nullptr;
    if (!element) return false;
    const auto& elements = *array_field(holder->props + aggregate->offset + list->offset);
    const Property* arrays[4] = {member(element, "VertexData"), member(element, "FaceNormalDirections"),
                                 member(element, "EdgeDirections"), member(element, "FaceTriData")};
    const Property* box = member(element, "ElemBox");
    const Property *lo = member(box, "Min"), *hi = member(box, "Max");
    for (int i = 0; i < 4; ++i) {
        const Property* inner = arrays[i] && arrays[i]->pk == PropKind::Array ? prop_inner(arrays[i]) : nullptr;
        if (!inner || inner->elem_size != (i == 3 ? 4 : 12)) return false;
    }
    if (!lo || !hi || (elements.num > 0 && !elements.data)) return false;
    for (int32_t i = 0; i < elements.num; ++i) {
        const auto* data = reinterpret_cast<const uint8_t*>(elements.data) + size_t(i) * size_t(element->elem_size);
        const auto array = [&](int k) -> const ScriptArray& { return *array_field(data + arrays[k]->offset); };
        LocalHull hull;
        hull.source = source;
        std::memcpy(&hull.box.lo, data + box->offset + lo->offset, sizeof(Vec3));
        std::memcpy(&hull.box.hi, data + box->offset + hi->offset, sizeof(Vec3));
        std::vector<Vec3>* lists[] = {&hull.points, &hull.faces, &hull.edges};
        for (int k = 0; k < 3; ++k) {
            const auto& from = array(k);
            // Vertices without a normal are a hull that the PC never meets: it has no planes (Escape_R1, StaticMeshActor_263).
            if (k && from.num <= 0) {
                hull.flat |= k == 1;
                continue;
            }
            if (from.num <= 0 || !from.data) return false;
            const auto* first = reinterpret_cast<const Vec3*>(from.data);
            lists[k]->assign(first, first + from.num);
        }
        const auto& corners = array(3);
        const auto* index = reinterpret_cast<const int32_t*>(corners.data);
        for (int32_t k = 0; index && k + 2 < corners.num; k += 3) {
            const std::array<int32_t, 3> side{index[k], index[k + 1], index[k + 2]};
            for (const int32_t at : side) if (at < 0 || size_t(at) >= hull.points.size()) return false;
            hull.sides.push_back(side);
        }
        out->push_back(std::move(hull));
    }
    // Box elements come behind the hulls, like on the PC. Points: the three axes and the middle of TM. Faces: X Y Z.
    const Property* boxes = member(aggregate, "BoxElems");
    const Property* one = boxes && boxes->pk == PropKind::Array ? prop_inner(boxes) : nullptr;
    const Property *tm = member(one, "TM"), *size[3] = {member(one, "X"), member(one, "Y"), member(one, "Z")};
    if (source != CollisionSource::Convex || !tm || !size[0] || !size[1] || !size[2]) return true;
    const auto& found = *array_field(holder->props + aggregate->offset + boxes->offset);
    for (int32_t i = 0; found.data && i < found.num; ++i) {
        const auto* data = reinterpret_cast<const uint8_t*>(found.data) + size_t(i) * size_t(one->elem_size);
        float m[16], length[3];
        std::memcpy(m, data + tm->offset, sizeof m);
        for (int k = 0; k < 3; ++k) std::memcpy(&length[k], data + size[k]->offset, 4);
        LocalHull box;
        box.source = CollisionSource::Box;
        for (int row = 0; row < 4; ++row) box.points.push_back({m[row * 4], m[row * 4 + 1], m[row * 4 + 2]});
        box.faces.push_back({length[0], length[1], length[2]});
        Vec3 wide{0, 0, 0};
        for (int k = 0; k < 3; ++k) {
            const Vec3& a = box.points[size_t(k)];
            const float half = std::fabs(length[k]) * .5f;
            wide = add(wide, {std::fabs(a.x) * half, std::fabs(a.y) * half, std::fabs(a.z) * half});
        }
        box.box = {sub(box.points[3], wide), add(box.points[3], wide)};
        out->push_back(std::move(box));
    }
    return true;
}

const char* collision_source_name(CollisionSource s) {
    switch (s) {
    case CollisionSource::Bsp: return "bsp";
    case CollisionSource::Brush: return "brush";
    case CollisionSource::StaticMesh: return "mesh";
    case CollisionSource::Convex: return "convex";
    case CollisionSource::Box: return "box";
    case CollisionSource::Sphere: return "sphere";
    case CollisionSource::Synthetic: return "synthetic";
    case CollisionSource::Terrain: return "terrain";
    default: return "none";
    }
}

void collision_rot_axes(int32_t pitch, int32_t yaw, int32_t roll, float x[3], float y[3],
                        float z[3]) {
    rot_axes(pitch, yaw, roll, x, y, z);
}

// Where the hulls of a component stand by the numbers of its actor and its own, as the PC works it out.
static PcMatrix pc_placement(Object* a, Object* c, Vec3* scale) {
    const float draw = prop_float(a, "DrawScale", 1.f), own = prop_float(c, "Scale", 1.f);
    const Vec3 draw3 = prop_vec(a, "DrawScale3D", {1, 1, 1}), own3 = prop_vec(c, "Scale3D", {1, 1, 1});
    *scale = {own3.x * own * (draw3.x * draw), draw3.y * draw * (own3.y * own), draw3.z * draw * (own3.z * own)};
    return pc_component_matrix(
        pc_actor_matrix(prop_vec(a, "Location", {}), prop_rot(a, "Rotation"), draw, draw3, prop_vec(a, "PrePivot", {})),
        {prop_vec(c, "Translation", {}), prop_rot(c, "Rotation"), own, own3,
         {prop_bool(c, "AbsoluteTranslation", false), prop_bool(c, "AbsoluteRotation", false), prop_bool(c, "AbsoluteScale", false)}});
}

struct CollisionGeometry::MovingBrush {
    Object* actor = nullptr;
    Object* component = nullptr;
    Group flags;
    std::vector<Vec3> local_vertices;
    std::vector<alc3::LocalHull> hulls;  // of its BrushAggGeom, in its own space
    mutable PcHullSpace space;
    mutable CollisionGeometry placed;
    mutable InstanceTransform last;
    mutable bool have_transform = false;

    bool admits(const Object* only, const Vec3& extent) const {
        if (prop_bool(actor, flags.actor_deleted, false)) return false;
        if (only) return only == component;
        if (!prop_bool(actor, flags.actor_collision, true) ||
            !flags.actor_block.read(actor, true) ||
            !prop_bool(component, flags.component_collision, true) ||
            !flags.component_block.read(component, true)) return false;
        const bool ray = extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
        return (ray ? flags.block_ray : flags.block_box).read(component, true);
    }

    const CollisionGeometry& geometry() const {
        const InstanceTransform now = actor_transform(actor);
        if (!have_transform || std::memcmp(last.m, now.m, sizeof now.m) ||
            std::memcmp(&last.scale, &now.scale, sizeof now.scale)) {
            for (size_t i = 0; i < local_vertices.size(); ++i)
                transform_point(now.m, now.scale, local_vertices[i], &placed.vertices_[i]);
            if (have_transform) placed.refit_bounds();
            else placed.finalize();
            if (!hulls.empty()) {
                Vec3 scale;
                const PcMatrix matrix = pc_placement(actor, component, &scale);
                space = PcHullSpace(matrix, scale);
            }
            last = now;
            have_transform = true;
        }
        return placed;
    }

    // A box meets the brush as a whole, like a brush that stands still (query_instanced, by_hull). Only the whole can tell
    // whether a box that it was switched on around may leave.
    bool by_hull(const Vec3& extent) const {
        return !no_moving_hull && !hulls.empty() && (extent.x != 0.f || extent.y != 0.f || extent.z != 0.f) && geometry().triangle_count() && space.valid;
    }
    template <class Test>
    void each_hull(Test test) const {
        for (const auto& h : hulls)
            if (!h.flat) test(HullView{h.points.data(), uint32_t(h.points.size()), h.faces.data(), uint32_t(h.faces.size()), h.edges.data(), uint32_t(h.edges.size())});
    }
    CollisionHit box_move(const Vec3& start, const Vec3& motion, const Vec3& extent) const {
        const Vec3 from = space.local(start), to = space.local(add(start, motion));
        HullAnswer first;
        each_hull([&](const HullView& hull) {
            const auto contact = box_hull_check(hull, space.axes, from, to, extent);
            if (contact.kind != HullAnswer::Miss && contact.time < first.time) first = contact;
        });
        if (first.kind == HullAnswer::Miss) return {};
        CollisionHit hit{true, first.time, add(start, mul(motion, first.time)), space.world_normal(first.normal),
                         actor, component, CollisionSource::Brush, -1};
        hit.start_penetrating = first.kind == HullAnswer::Inside;
        return hit;
    }
    bool box_stands_in(const Vec3& at, const Vec3& extent, CollisionHit* out) const {
        const Vec3 from = space.local(at);
        bool inside = false;
        each_hull([&](const HullView& hull) {
            float depth;
            Vec3 n;
            if (!box_hull_point(hull, space.axes, from, extent, &depth, &n)) return;
            inside = true;
            if (out) *out = {true, 0.f, space.world({n.x * depth + from.x, n.y * depth + from.y, n.z * depth + from.z}),
                             space.world_normal(n), actor, component, CollisionSource::Brush, -1};
        });
        return inside;
    }
    bool point_check(const Vec3& at, const Vec3& extent, CollisionHit* out = nullptr) const {
        return by_hull(extent) ? box_stands_in(at, extent, out) : geometry().point_check(at, extent, out);
    }
};

struct CollisionGeometry::InstancedMover {
    struct Pose {
        Vec3 location{};
        Rot3 rotation{};
        float draw_scale = 1.f;
        Vec3 draw_scale3d{1.f, 1.f, 1.f};
        Vec3 component_scale{1.f, 1.f, 1.f};
        Vec3 pivot{}, translation{};
        Rot3 component_rotation{};
        float uniform_scale = 1.f;
        uint32_t absolute = 0;
    };
    static_assert(sizeof(Pose) == 24 * sizeof(uint32_t), "compare pose bits without padding");

    InstancedMover(uint32_t slot, Object* actor, Object* component)
        : actor(actor), component(component), index(slot),
          full_transform(component->package && component->package->summary().is_me()) {}

    // Every query reads these of a mover that stands still, so they come first
    // and together. The box is the first member of `placed`.
    Object* actor;
    Object* component;
    mutable Class* owner_class = nullptr;
    mutable Class* component_class = nullptr;
    BoundFlag shared_collision;
    mutable MoverPoseBlocks blocks;
    mutable alc3::Instance placed{};
    // The number of this placement, new for each one, and the sweeps that
    // reached its box since. The high bit keeps it apart from the static ones.
    mutable uint32_t pose_id = 0;
    mutable uint32_t visits = 0;
    mutable const MoverRest* rest = nullptr;  // of the last row, the best guess for the next

    uint32_t index;
    mutable int32_t location = -1, rotation = -1, draw_scale = -1;
    mutable int32_t draw_scale3d = -1, component_scale = -1;
    mutable int32_t pivot = -1, translation = -1, component_rotation = -1, uniform_scale = -1;
    mutable BoundFlag absolute_translation, absolute_rotation, absolute_scale;
    bool full_transform;
    mutable bool valid = false;
    mutable Pose pose;

    // Same bits as when `placed` was made, read from the live objects.
    bool unmoved() const {
        const Object* owner = component->outer;
        return !pose_slow && blocks.ready && owner && owner->cls == owner_class &&
               component->cls == component_class && blocks.matches(owner->props, component->props);
    }
};

// The pose words that nearly all movers have in common: scales, pivot and the
// component's own transform, with their layout. One copy serves them all, so
// it stays in the cache during a scan.
struct CollisionGeometry::MoverRest {
    Class* owner_class;
    Class* component_class;
    int32_t origin, scale, local;
    uint32_t flags, mask, saved_flags;
    std::array<uint8_t, 28 + 40> bytes;
};

// 64 bytes on the Vita, two cache lines. A mover with its collision off needs
// only the first four words. `rest` is null until the key and the box describe
// InstancedMover::placed, and again as soon as that placement changes.
struct CollisionGeometry::MoverRow {
    Object* actor;
    Object* component;
    const MoverRest* rest;
    BoundFlag shared_collision;
    std::array<uint8_t, 24> origin;  // Location and Rotation
    alc3::Box box;

    // The test of InstancedMover::unmoved, on the same live bytes.
    bool unmoved() const {
        if (!rest) return false;
        const Object* owner = component->outer;
        if (!owner || owner->cls != rest->owner_class || component->cls != rest->component_class) return false;
        const uint8_t *a = owner->props, *c = component->props;
        if (!a || !c || MoverPoseBlocks::differ<24>(origin.data(), a + rest->origin)) return false;
        uint32_t word;
        std::memcpy(&word, c + rest->flags, sizeof word);
        return !(MoverPoseBlocks::differ<28>(rest->bytes.data(), a + rest->scale) |
                 MoverPoseBlocks::differ<40>(rest->bytes.data() + 28, c + rest->local) |
                 ((word & rest->mask) ^ rest->saved_flags));
    }
};
static_assert(sizeof(alc3::Box) == 24);

struct CollisionGeometry::NearMover {
    alc3::Box box;
    uint32_t index;
};

// Stationary pawns repeat identical probes on a small set of placements.
// Cache only the immutable mesh traversal, after all live group filters.
// The incoming time and rank matter: traversal prunes against the best hit
// so far. No object or cooked-data addresses survive in these records.
struct CollisionGeometry::SweepCache {
    // The path_slow comparison retains the former per-geometry table.
    std::unique_ptr<alc3::SweepMemo::Entry[]> original;

    // Keep a small working set of projected leaves per resident geometry.
    // `instance` is a static placement or the number of a mover's placement.
    struct Leaves {
        uint32_t instance = UINT32_MAX;
        Vec3 center;
        alc3::Node nodes[24];
        unsigned count;
    };
    Leaves nearby[16];
    template<class Project>
    const Leaves* candidates(uint32_t instance, const alc3::Node* nodes, Project project,
                             const Vec3& start, const Vec3& dir, const Vec3& extent);
    unsigned next = 0;
};

void CollisionGeometry::clear_sweep_cache() {
    mover_window_.batch = 0;
    mover_list_.mark = 0;
    sweep_cache_.reset();
}

CollisionGeometry::CollisionGeometry() = default;
CollisionGeometry::~CollisionGeometry() = default;

void CollisionGeometry::clear() {
    mover_window_.batch = 0;
    mover_list_.mark = 0;
    sweep_cache_.reset();
    moving_brushes_.clear();
    replacement_meshes_.clear();
    instanced_movers_.clear();
    mover_rows_.clear();
    mover_rests_.clear();
    mover_batches_.clear();
    instanced_mover_mask_.clear();
    spare_movers_.clear();
    mesh_choices_.clear();
    instanced_.reset();
    component_places_.clear();
    mesh_parts_.clear();
    shared_meshes_.clear();
    hull_spaces_.reset();
    face_trees_.reset();
    bsp_places_.clear();
    level_relocations_ = 0;
    level_block_.reset();
    level_vertices_ = nullptr; level_triangles_ = nullptr; level_order_ = nullptr;
    level_nodes_ = nullptr; level_groups_ = nullptr;
    vertices_.clear();
    triangles_.clear();
    sections_.clear();
    materials_.clear();
    groups_.clear();
    order_.clear();
    nodes_.clear();
    vertex_table_.clear();
    vertex_count_ = 0;
    stats_ = CollisionStats{};
    notes_.clear();
}

namespace {

uint32_t float_bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    return u;
}

// FNV-style mix of the three position bit patterns. Kept exact: equal
// positions hash equally, different bit patterns are never assumed equal.
uint32_t vertex_hash(uint32_t x, uint32_t y, uint32_t z) {
    uint32_t h = x * 16777619u;
    h ^= y;
    h *= 16777619u;
    h ^= z;
    h *= 16777619u;
    h ^= h >> 16;
    return h;
}

}  // namespace

// Returns the pool index of `p`, merging an exactly equal position (all three
// floats bit-identical) and appending a new one otherwise. Exact equality keeps
// -0.0f and +0.0f apart, so every later expression sees the same bits it would
// have seen from a per-triangle copy.
uint32_t CollisionGeometry::vertex_index(const Vec3& p) {
    if (vertex_table_.empty()) vertex_table_.assign(1024, 0);
    const uint32_t bx = float_bits(p.x), by = float_bits(p.y), bz = float_bits(p.z);
    uint32_t slot = vertex_hash(bx, by, bz) & uint32_t(vertex_table_.size() - 1);
    for (;;) {
        const uint32_t e = vertex_table_[slot];
        if (e == 0) break;
        const Vec3& q = vertices_[e - 1];
        if (float_bits(q.x) == bx && float_bits(q.y) == by && float_bits(q.z) == bz)
            return e - 1;
        slot = (slot + 1) & uint32_t(vertex_table_.size() - 1);
    }
    const uint32_t index = uint32_t(vertices_.size());
    vertices_.push_back(p);
    vertex_table_[slot] = index + 1;
    ++vertex_count_;
    if (vertex_count_ * 4 >= vertex_table_.size() * 3) {
        std::vector<uint32_t> table(vertex_table_.size() * 2, 0);
        const uint32_t mask = uint32_t(table.size() - 1);
        for (size_t i = 0; i < vertices_.size(); ++i) {
            const Vec3& q = vertices_[i];
            uint32_t s = vertex_hash(float_bits(q.x), float_bits(q.y), float_bits(q.z)) & mask;
            while (table[s] != 0) s = (s + 1) & mask;
            table[s] = uint32_t(i) + 1;
        }
        vertex_table_.swap(table);
    }
    return index;
}

// Groups are created in runs (one BSP, one brush volume, one mesh instance),
// so the last-group check keeps the linear search off the per-triangle path.
uint32_t CollisionGeometry::group_index(Object* actor, Object* component,
                                        CollisionSource source, uint8_t blocks) {
    if (!groups_.empty()) {
        const Group& g = groups_.back();
        if (g.actor == actor && g.component == component && g.source == uint8_t(source) &&
            g.blocks == blocks)
            return uint32_t(groups_.size() - 1);
    }
    for (size_t i = 0; i < groups_.size(); ++i) {
        const Group& g = groups_[i];
        if (g.actor == actor && g.component == component && g.source == uint8_t(source) &&
            g.blocks == blocks)
            return uint32_t(i);
    }
    Group g;
    g.actor = actor;
    g.component = component;
    g.source = uint8_t(source);
    g.blocks = blocks;
    bind_group_properties(g);
    groups_.push_back(g);
    return uint32_t(groups_.size() - 1);
}

void CollisionGeometry::BoundFlag::bind(const Property* property) {
    binding = UINT32_MAX;
    if (!property || property->pk != PropKind::Bool || !property->bool_mask ||
        property->offset < 0 || uint32_t(property->offset) >= (UINT32_MAX >> 5)) return;
    uint32_t bit = 0;
    for (uint32_t mask = property->bool_mask; (mask & 1u) == 0; mask >>= 1) ++bit;
    binding = (uint32_t(property->offset) << 5) | bit;
}

bool CollisionGeometry::BoundFlag::read(const Object* object, bool fallback) const {
    if (binding == UINT32_MAX || !object || !object->props) return fallback;
    uint32_t value = 0;
    std::memcpy(&value, object->props + (binding >> 5), sizeof value);
    return (value & (1u << (binding & 31u))) != 0;
}

void CollisionGeometry::bind_group_properties(Group& g) {
    g.actor_collision = find_prop(g.actor, "bCollideActors");
    g.actor_deleted = find_prop(g.actor, "bDeleteMe");
    g.component_collision = find_prop(g.component, "CollideActors");
    g.block_ray.bind(find_prop(g.component, "BlockZeroExtent"));
    g.block_box.bind(find_prop(g.component, "BlockNonZeroExtent"));
    g.actor_block.bind(find_prop(g.actor, "bBlockActors"));
    g.component_block.bind(find_prop(g.component, "BlockActors"));
}

size_t CollisionGeometry::native_group_size() {
    static_assert(sizeof(Group) <= 64, "native groups must fit existing collision bundles");
    return sizeof(Group);
}

bool CollisionGeometry::group_enabled(const Group& g, bool ray) const {
    if (g.replaced_brush || prop_bool(g.actor, g.actor_deleted, false) || has_mesh_replacement(g.component) ||
        !prop_bool(g.actor, g.actor_collision, true) ||
        !prop_bool(g.component, g.component_collision, true)) return false;
    if (g.source == uint8_t(CollisionSource::Brush) && g.component) {
        return g.actor_block.read(g.actor, true) &&
               g.component_block.read(g.component, true) &&
               (ray ? g.block_ray : g.block_box).read(g.component, true);
    }
    return true;
}

bool CollisionGeometry::Group::unused_shape(bool ray) const {
    if ((blocks & MeshPolicy) || !component || !component->package || !component->package->summary().is_me()) return false;
    switch (CollisionSource(source)) {
    case CollisionSource::StaticMesh: return !by_faces(ray);
    case CollisionSource::Convex:
    case CollisionSource::Box:
    case CollisionSource::Sphere: return by_faces(ray);
    default: return false;
    }
}

// Two bodies meet when one of them has the channel of the other in its mask (0x00f8c6b0, 0x00ac525d). The flags of
// RBCollideWithChannels are the channels in their order.
static bool bodies_meet(const Object* one, const Object* other) {
    const auto wants = [](const Object* o, uint8_t channel) {
        const auto* p = find_prop(const_cast<Object*>(o), "RBCollideWithChannels");
        if (!p || p->pk != PropKind::Struct || !p->ref || !o->props) return true;
        for (const Property* q : static_cast<Struct*>(p->ref)->all_props) {
            if (q->pk != PropKind::Bool || channel--) continue;
            uint32_t bits = 0;
            std::memcpy(&bits, o->props + p->offset + q->offset, sizeof bits);
            return (bits & q->bool_mask) != 0;
        }
        return false;
    };
    const auto channel = [](const Object* o) {
        const auto* p = find_prop(const_cast<Object*>(o), "RBChannel");
        return p && o->props ? o->props[p->offset] : uint8_t(0);
    };
    return wants(one, channel(other)) || wants(other, channel(one));
}

bool CollisionGeometry::trace_group_enabled(const Group& g, uint8_t extent_mask,
                                            const Object* only, const LineTraceQuery* query) const {
    const auto source = CollisionSource(g.source);
    if (query && query->part != LineTraceQuery::Part::All &&
        (source == CollisionSource::Bsp) != (query->part == LineTraceQuery::Part::Bsp)) return false;
    if (query && query->body && source == CollisionSource::Brush && g.component)
        return !g.replaced_brush && !prop_bool(g.actor, g.actor_deleted, false) && prop_bool(g.component, "BlockRigidBody", false) &&
               bodies_meet(query->body, g.component);
    if (g.blocks & Group::MeshPolicy) {
        if (!g.admits(extent_mask == 1, query && query->complex)) return false;
    } else if (query && query->complex && source == CollisionSource::StaticMesh) {
        if (!(extent_mask == 1 ? g.block_ray : g.block_box).read(g.component, true)) return false;
    } else {
        if (query && query->complex &&
            (source == CollisionSource::Convex || source == CollisionSource::Box ||
             source == CollisionSource::Sphere)) return false;
        if (!(g.blocks & extent_mask)) return false;
    }
    if (only) return g.component == only && !g.replaced_brush && !prop_bool(g.actor, g.actor_deleted, false) &&
                     !has_mesh_replacement(g.component);
    // AActor::IsBlockedBy (0x00b91db0): a move passes an actor or a component that blocks nobody, also when a script or a
    // mover takes the flag away for a moment.
    if (query && query->td_move_extent &&
        !(g.actor_block.read(g.actor, true) && g.component_block.read(g.component, true))) return false;
    const auto ask = [&] {
        return group_enabled(g, extent_mask == 1) && (!query || query->accepts(g.actor, g.component, source));
    };
    if (!query || !query->rules || !query->sweep_batch || batch_groups_slow) return ask();
    struct Kept {
        uint64_t batch = 0;
        const Group* group = nullptr;
        uint32_t rules = 0;
        uint8_t mask = 0;
        bool on = false;
    };
    static Kept kept[256];
    auto& k = kept[((uint32_t(uintptr_t(&g) >> 3) ^ query->rules) * 0x9e3779b1u) >> 24];
    if (k.batch == query->sweep_batch && k.group == &g && k.rules == query->rules && k.mask == extent_mask) {
#if ME_HOST_CHECKS
        static const bool check = std::getenv("ME_CHECK_BATCH_GROUPS") != nullptr;
        if (check) {
            struct Audit {
                unsigned long long kept = 0, off = 0, differences = 0;
                ~Audit() {
                    std::fprintf(stderr, "ME_CHECK_BATCH_GROUPS kept=%llu off=%llu differences=%llu\n", kept, off, differences);
                }
            };
            static Audit audit;
            ++audit.kept;
            audit.off += !k.on;
            audit.differences += k.on != ask();
        }
#endif
        return k.on;
    }
    k = {query->sweep_batch, &g, query->rules, extent_mask, ask()};
    return k.on;
}

void LineTraceQuery::collect(const CollisionHit& hit) const {
    for (CollisionHit& entry : *hits) {
        if ((entry.source == CollisionSource::Bsp && hit.source == CollisionSource::Bsp) ||
            (entry.actor == hit.actor && entry.component == hit.component)) {
            if (hit.time < entry.time) entry = hit;
            return;
        }
    }
    hits->push_back(hit);
}

Vec3 CollisionGeometry::triangle_normal(const Triangle& t) const {
    const Vec3 a = vertex_data()[t.v[0]], b = vertex_data()[t.v[1]], c = vertex_data()[t.v[2]];
    return normalize(cross(sub(b, a), sub(c, a)));
}

Vec3 CollisionGeometry::triangle_min(const Triangle& t) const {
    const Vec3 a = vertex_data()[t.v[0]], b = vertex_data()[t.v[1]], c = vertex_data()[t.v[2]];
    return v3(min3(a.x, b.x, c.x), min3(a.y, b.y, c.y), min3(a.z, b.z, c.z));
}

Vec3 CollisionGeometry::triangle_max(const Triangle& t) const {
    const Vec3 a = vertex_data()[t.v[0]], b = vertex_data()[t.v[1]], c = vertex_data()[t.v[2]];
    return v3(max3(a.x, b.x, c.x), max3(a.y, b.y, c.y), max3(a.z, b.z, c.z));
}

void CollisionGeometry::add_triangle(const Vec3& a, const Vec3& b, const Vec3& c, Object* actor,
                                     Object* component, CollisionSource source, bool blocks_ray,
                                     bool blocks_box, uint8_t complex_mask) {
    if(level_block_) throw std::logic_error("ALC1 geometry is immutable");
    const uint8_t blocks = (blocks_ray ? Group::Ray : 0) | (blocks_box ? Group::Box : 0) | complex_mask;
    if (!(blocks & (Group::Ray | Group::Box | Group::KdopRay | Group::KdopBox))) return;
    const Vec3 ab = sub(b, a), ac = sub(c, a);
    const Vec3 nrm = normalize(cross(ab, ac));
    if (length(nrm) < 0.5f) return;  // degenerate
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z) ||
        !std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.z) ||
        !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) ||
        !std::isfinite(nrm.x) || !std::isfinite(nrm.y) || !std::isfinite(nrm.z))
        return;
    Triangle t;
    t.v[0] = vertex_index(a);
    t.v[1] = vertex_index(b);
    t.v[2] = vertex_index(c);
    t.group = group_index(actor, component, source, blocks);
    triangles_.push_back(t);
}

void CollisionGeometry::add_box(const Vec3& center, const Vec3& half_extents, Object* actor,
                                Object* component, CollisionSource source, bool blocks_ray,
                                bool blocks_box) {
    const Vec3 lo = sub(center, half_extents);
    const Vec3 hi = add(center, half_extents);
    const Vec3 c[8] = {
        v3(lo.x, lo.y, lo.z), v3(hi.x, lo.y, lo.z), v3(hi.x, hi.y, lo.z), v3(lo.x, hi.y, lo.z),
        v3(lo.x, lo.y, hi.z), v3(hi.x, lo.y, hi.z), v3(hi.x, hi.y, hi.z), v3(lo.x, hi.y, hi.z)};
    const int faces[12][3] = {{0,2,1},{0,3,2},{4,5,6},{4,6,7},{0,1,5},{0,5,4},
                              {3,7,6},{3,6,2},{0,4,7},{0,7,3},{1,2,6},{1,6,5}};
    for (const auto& f : faces)
        add_triangle(c[f[0]], c[f[1]], c[f[2]], actor, component, source, blocks_ray, blocks_box);
}

void CollisionGeometry::add_transformed(const Vec3& a, const Vec3& b, const Vec3& c,
                                        const float* m, const Vec3& scale, Object* actor,
                                        Object* component, CollisionSource source,
                                        bool blocks_ray, bool blocks_box, uint8_t complex_mask) {
    Vec3 ta, tb, tc;
    transform_point(m, scale, a, &ta);
    transform_point(m, scale, b, &tb);
    transform_point(m, scale, c, &tc);
    if (!std::isfinite(ta.x) || !std::isfinite(ta.y) || !std::isfinite(ta.z) ||
        !std::isfinite(tb.x) || !std::isfinite(tb.y) || !std::isfinite(tb.z) ||
        !std::isfinite(tc.x) || !std::isfinite(tc.y) || !std::isfinite(tc.z))
        return;
    add_triangle(ta, tb, tc, actor, component, source, blocks_ray, blocks_box, complex_mask);
}

void CollisionGeometry::finalize() {
    if(level_block_) throw std::logic_error("ALC1 geometry is immutable; drop its level instead");
    perf::Zone zone(perf::kCollisionFinalize);
    // No vertex insertion follows: release the dedup table before BVH scratch.
    std::vector<uint32_t>().swap(vertex_table_);
    vertex_count_ = 0;
    // Compact growing geometry before allocating the BVH: shrink copies
    // must not overlap the completed tree.
    vertices_.shrink_to_fit();
    triangles_.shrink_to_fit();
    groups_.shrink_to_fit();
    order_.resize(triangles_.size());
    for (size_t i = 0; i < order_.size(); ++i) order_[i] = uint32_t(i);
    // The old tree is obsolete; do not overlap it with its replacement.
    std::vector<BvhNode>().swap(nodes_);
    if (!triangles_.empty()) {
        // A leaf holds at least three triangles, so a median-split tree has at
        // most 2*ceil(n/3)-1 nodes: reserving that avoids a reallocation (and
        // its transient copy) while the tree is built.
        nodes_.reserve(triangles_.size() * 2 / 3 + 8);
        // The split key of every triangle, computed once: the same
        // (bounds-min + bounds-max) * 0.5 the old per-triangle copy held, so
        // the tree shape and the leaf order do not change.
        std::vector<Vec3> centroids;
        centroids.reserve(triangles_.size());
        for (const Triangle& t : triangles_)
            centroids.push_back(mul(add(triangle_min(t), triangle_max(t)), 0.5f));
        build_node(0, uint32_t(triangles_.size()), centroids);
        // `centroids` is released here: it is a build-time split key only.
    }
    if (!triangles_.empty()) {
        bmin_ = triangle_min(triangles_[0]);
        bmax_ = triangle_max(triangles_[0]);
        for (const Triangle& t : triangles_) {
            const Vec3 lo = triangle_min(t);
            const Vec3 hi = triangle_max(t);
            bmin_.x = std::min(bmin_.x, lo.x);
            bmin_.y = std::min(bmin_.y, lo.y);
            bmin_.z = std::min(bmin_.z, lo.z);
            bmax_.x = std::max(bmax_.x, hi.x);
            bmax_.y = std::max(bmax_.y, hi.y);
            bmax_.z = std::max(bmax_.z, hi.z);
        }
    } else {
        bmin_ = bmax_ = Vec3{0, 0, 0};
    }
    order_.shrink_to_fit();
    nodes_.shrink_to_fit();
    size_t leaves = 0;
    for (const BvhNode& n : nodes_)
        if (n.count) ++leaves;
    stats_.triangles = triangles_.size();
    stats_.vertices = vertices_.size();
    stats_.groups = groups_.size();
    stats_.bvh_nodes = nodes_.size();
    stats_.bvh_leaves = leaves;
    stats_.vertex_bytes = vertices_.capacity() * sizeof(Vec3);
    stats_.triangle_bytes = triangles_.capacity() * sizeof(Triangle);
    stats_.order_bytes = order_.capacity() * sizeof(uint32_t);
    stats_.bvh_bytes = nodes_.capacity() * sizeof(BvhNode);
    stats_.group_bytes = groups_.capacity() * sizeof(Group);
    stats_.bytes = stats_.vertex_bytes + stats_.triangle_bytes + stats_.order_bytes +
                   stats_.bvh_bytes + stats_.group_bytes;
}

void CollisionGeometry::refit_bounds() {
    const auto include = [](BvhNode& node, const Vec3& lo, const Vec3& hi) {
        node.bmin = v3(std::min(node.bmin.x, lo.x), std::min(node.bmin.y, lo.y),
                      std::min(node.bmin.z, lo.z));
        node.bmax = v3(std::max(node.bmax.x, hi.x), std::max(node.bmax.y, hi.y),
                      std::max(node.bmax.z, hi.z));
    };
    for (size_t i = nodes_.size(); i-- > 0;) {
        auto& node = nodes_[i];
        if (node.count) {
            const auto& first = triangles_[order_[node.start]];
            node.bmin = triangle_min(first);
            node.bmax = triangle_max(first);
            for (uint32_t j = 1; j < node.count; ++j) {
                const auto& triangle = triangles_[order_[node.start + j]];
                include(node, triangle_min(triangle), triangle_max(triangle));
            }
        } else {
            const auto& left = nodes_[i + 1];
            const auto& right = nodes_[node.start];
            node.bmin = left.bmin;
            node.bmax = left.bmax;
            include(node, right.bmin, right.bmax);
        }
    }
    if (!nodes_.empty()) {
        bmin_ = nodes_.front().bmin;
        bmax_ = nodes_.front().bmax;
    }
}

bool CollisionGeometry::contains(const Vec3& p, float margin) const {
    if (triangle_count() == 0) return false;
    return p.x >= bmin_.x - margin && p.x <= bmax_.x + margin &&
           p.y >= bmin_.y - margin && p.y <= bmax_.y + margin &&
           p.z >= bmin_.z - margin && p.z <= bmax_.z + margin;
}

uint32_t CollisionGeometry::build_node(uint32_t start, uint32_t count,
                                       const std::vector<Vec3>& centroids) {
    const uint32_t index = uint32_t(nodes_.size());
    nodes_.push_back(BvhNode{});
    BvhNode node;
    if (count <= 6) {
        // The order of a leaf decides between coincident faces. What nth_element leaves is not the same with each compiler.
        std::sort(order_.begin() + start, order_.begin() + start + count);
        const Triangle& first = triangles_[order_[start]];
        node.bmin = triangle_min(first);
        node.bmax = triangle_max(first);
        for (uint32_t i = 1; i < count; ++i) {
            const Triangle& t = triangles_[order_[start + i]];
            const Vec3 lo = triangle_min(t);
            const Vec3 hi = triangle_max(t);
            node.bmin.x = std::min(node.bmin.x, lo.x);
            node.bmin.y = std::min(node.bmin.y, lo.y);
            node.bmin.z = std::min(node.bmin.z, lo.z);
            node.bmax.x = std::max(node.bmax.x, hi.x);
            node.bmax.y = std::max(node.bmax.y, hi.y);
            node.bmax.z = std::max(node.bmax.z, hi.z);
        }
        node.start = start;
        node.count = count;
        nodes_[index] = node;
        return index;
    }
    Vec3 cmin = centroids[order_[start]];
    Vec3 cmax = cmin;
    for (uint32_t i = 1; i < count; ++i) {
        const Vec3 c = centroids[order_[start + i]];
        cmin.x = std::min(cmin.x, c.x);
        cmin.y = std::min(cmin.y, c.y);
        cmin.z = std::min(cmin.z, c.z);
        cmax.x = std::max(cmax.x, c.x);
        cmax.y = std::max(cmax.y, c.y);
        cmax.z = std::max(cmax.z, c.z);
    }
    const Vec3 ext = sub(cmax, cmin);
    int axis = 0;
    if (ext.y > ext.x) axis = 1;
    if (ext.z > (axis == 0 ? ext.x : ext.y)) axis = 2;
    const uint32_t mid = start + count / 2;
    std::nth_element(order_.begin() + start, order_.begin() + mid, order_.begin() + start + count,
                     [&](uint32_t a, uint32_t b) {
                         const float ac = axis == 0 ? centroids[a].x : axis == 1 ? centroids[a].y : centroids[a].z;
                         const float bc = axis == 0 ? centroids[b].x : axis == 1 ? centroids[b].y : centroids[b].z;
                         return ac < bc || (ac == bc && a < b);
                     });
    const uint32_t left = build_node(start, mid - start, centroids);
    const uint32_t right = build_node(mid, start + count - mid, centroids);
    // The union of the children's boxes is the union of every triangle box in
    // this range: min/max do not round, so the node boxes keep the old bits.
    const BvhNode& ln = nodes_[left];
    const BvhNode& rn = nodes_[right];
    nodes_[index].bmin = v3(std::min(ln.bmin.x, rn.bmin.x), std::min(ln.bmin.y, rn.bmin.y),
                            std::min(ln.bmin.z, rn.bmin.z));
    nodes_[index].bmax = v3(std::max(ln.bmax.x, rn.bmax.x), std::max(ln.bmax.y, rn.bmax.y),
                            std::max(ln.bmax.z, rn.bmax.z));
    // Depth-first layout: the left child is the next node, so only the right
    // child index needs storing. count == 0 marks an internal node.
    nodes_[index].start = right;
    nodes_[index].count = 0;
    return index;
}

// Shared by every box visited by a trace. Keep parallel flags separate
// because very large directions can produce flushed-to-zero reciprocals.
struct SlabDirection {
    float inverse[3];
    bool parallel[3];

    explicit SlabDirection(const Vec3& dir) {
        const float d[] = {dir.x, dir.y, dir.z};
        for (int a = 0; a < 3; ++a) {
            parallel[a] = std::fabs(d[a]) < 1e-12f;
            inverse[a] = parallel[a] ? 0.f : 1.f / d[a];
        }
    }
};

namespace {

// Clip one axis at a time so an X or Y miss never has to expand the
// remaining bounds. An unordered bound must not narrow the interval.
struct SlabInterval {
    float first, last;

    bool clip(float lo, float hi, float start, const SlabDirection& slabs, int axis) {
        if (slabs.parallel[axis]) return !(start < lo || start > hi);
        const float inv = slabs.inverse[axis];
        float tn = (lo - start) * inv, tf = (hi - start) * inv;
        if (tn > tf) std::swap(tn, tf);
        if (tn > first) first = tn;
        if (tf < last) last = tf;
        return !(first > last);
    }
};

bool slab_test(const Vec3& lo, const Vec3& hi, const Vec3& extent, const Vec3& start,
               const SlabDirection& slabs, float max_time, float* tnear) {
    SlabInterval time{0.f, max_time};
    if (!time.clip(lo.x - extent.x, hi.x + extent.x, start.x, slabs, 0) ||
        !time.clip(lo.y - extent.y, hi.y + extent.y, start.y, slabs, 1) ||
        !time.clip(lo.z - extent.z, hi.z + extent.z, start.z, slabs, 2)) return false;
    *tnear = time.first;
    return true;
}

// Use the same move-relative subtraction as the blocking triangle kernel.
// Adding the extent to a world coordinate first can round a node boundary
// inward and prune the triangle that should win an equal-time tie.
bool blocking_node(const Vec3& lo, const Vec3& hi, const Vec3& extent,
                   const Vec3& start, const SlabDirection& slabs, float best) {
    // Floor probes have only one moving slab. Keep the two rounded
    // subtractions and the original parallel threshold on every axis.
    if (slabs.parallel[0] && slabs.parallel[1]) {
        if ((lo.x - start.x) - extent.x > 0.f || (hi.x - start.x) + extent.x < 0.f ||
            (lo.y - start.y) - extent.y > 0.f || (hi.y - start.y) + extent.y < 0.f) return false;
        const float low = (lo.z - start.z) - extent.z;
        const float high = (hi.z - start.z) + extent.z;
        if (slabs.parallel[2]) return !(low > 0.f || high < 0.f) && 0.f <= best + 4e-6f;
        float near = low * slabs.inverse[2], far = high * slabs.inverse[2];
        if (near > far) std::swap(near, far);
        near = std::max(0.f, near);
        return near <= std::min(1.f, far) && near <= best + 4e-6f;
    }
    SlabInterval time{0.f, 1.f};
    return time.clip((lo.x - start.x) - extent.x, (hi.x - start.x) + extent.x, 0.f, slabs, 0) &&
           time.clip((lo.y - start.y) - extent.y, (hi.y - start.y) + extent.y, 0.f, slabs, 1) &&
           time.clip((lo.z - start.z) - extent.z, (hi.z - start.z) + extent.z, 0.f, slabs, 2) &&
           time.first <= best + 4e-6f;
}

bool ray_triangle(const Vec3& start, const Vec3& dir, const Vec3& a, const Vec3& b, const Vec3& c,
                  float* t) {
    const Vec3 e1 = sub(b, a), e2 = sub(c, a);
    const Vec3 h = cross(dir, e2);
    const float det = dot(e1, h);
    if (std::fabs(det) < 1e-12f) return false;
    const float inv = 1.0f / det;
    const Vec3 s = sub(start, a);
    const float u = inv * dot(s, h);
    if (u < -1e-5f || u > 1.0f + 1e-5f) return false;
    const Vec3 q = cross(s, e1);
    const float v = inv * dot(dir, q);
    if (v < -1e-5f || u + v > 1.0f + 1e-5f) return false;
    const float tt = inv * dot(e2, q);
    if (tt < 0.0f) return false;
    *t = tt;
    return true;
}

// FKConvexElem::LineCheck (PC 0x00dd2000, reached from UBrushComponent::LineCheck): a ray that
// starts inside a volume touches it at time 0 and the contact faces the ray. The faces alone would
// report the way out. A start on a face that the ray enters is the contact of that face.
// A volume that is not convex is several elements on the PC: it keeps its faces.
template <class Corners>
bool ray_starts_inside(const Vec3& start, const Vec3& dir, size_t triangles, Corners corners) {
    Vec3 middle{}, t[3], other[3];
    for (size_t i = 0; i < triangles; ++i) {
        corners(i, t);
        for (const auto& p : t) middle = add(middle, mul(p, 1.f / float(3 * triangles)));
    }
    const auto outward = [&] {
        const Vec3 n = normalize(cross(sub(t[1], t[0]), sub(t[2], t[0])));
        return dot(n, sub(middle, t[0])) > 0.f ? mul(n, -1.f) : n;
    };
    for (size_t i = 0; i < triangles; ++i) {
        corners(i, t);
        const Vec3 n = outward();
        const float distance = dot(n, sub(start, t[0]));
        if (distance > 0.f || (distance == 0.f && dot(n, dir) < 0.f)) return false;
    }
    for (size_t i = 0; i < triangles; ++i) {
        corners(i, t);
        const Vec3 n = outward();
        for (size_t k = 0; k < triangles; ++k) {
            corners(k, other);
            for (const auto& p : other)
                if (dot(n, sub(p, t[0])) > .5f) return false;
        }
    }
    return triangles != 0;
}

Vec3 facing_ray(const Vec3& dir) {
    return dot(dir, dir) > 0.f ? mul(normalize(dir), -1.f) : v3(0, 0, 1);
}

// UModel::LineCheck (PC 0x00f0c3b0, walk 0x00f0af50): the walk of the tree stops at the first solid
// leaf, so a ray that starts in solid BSP touches it at time 0. The faces only show the way out,
// through the back of one. The walk takes a start less than .001 behind a plane as in front of it.
bool bsp_contact_at_start(CollisionHit& hit, const Vec3& start, const Vec3& dir) {
    if (!hit.hit || hit.source != CollisionSource::Bsp || !hit.actor || !hit.actor->package ||
        !hit.actor->package->summary().is_me() || !(dot(hit.normal, dir) * hit.time > .001f)) return false;
    hit.time = 0.f;
    hit.location = start;
    hit.normal = mul(hit.normal, -1.f);
    return true;
}

// The box swept against a triangle is a ray against the triangle grown by
// the box. Pass each plane's outward normal, a point on the triangle and
// the box support along that normal. The legacy test uses one plane per
// edge. A convex body sweep also needs the bevels formed by the box axes.
template <class Plane>
bool expanded_triangle_planes(const Vec3& extent, const Vec3& a, const Vec3& b, const Vec3& c,
                              const Vec3& normal, Plane plane, bool box_axes = false) {
    auto support = [&](const Vec3& n) {
        return std::fabs(extent.x * n.x) + std::fabs(extent.y * n.y) + std::fabs(extent.z * n.z);
    };
    const float sp = support(normal);
    if (!plane(normal, a, sp)) return false;
    if (!plane(mul(normal, -1.0f), a, sp)) return false;
    const Vec3 verts[3] = {a, b, c};
    const Vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; ++i) {
        const Vec3& p0 = verts[i];
        const Vec3& p1 = verts[(i + 1) % 3];
        const Vec3& other = verts[(i + 2) % 3];
        const Vec3 edge = sub(p1, p0);
        // GOG FKConvexElem::LineCheck (0xdd26be) crosses each hull
        // edge with the three box axes. A single in-plane edge normal
        // can turn the top of an angled plank into a steep side contact.
        for (int j = 0; j < (box_axes ? 3 : 1); ++j) {
            Vec3 m = normalize(cross(edge, box_axes ? axes[j] : normal));
            if (dot(m, m) < .25f) {
                if (box_axes) continue;  // Parallel edges contribute no separating axis.
                return false;
            }
            if (dot(m, sub(other, p0)) > 0.0f) m = mul(m, -1.0f);
            if (!plane(m, p0, support(m))) return false;
        }
    }
    const Vec3 bmin = v3(min3(a.x, b.x, c.x), min3(a.y, b.y, c.y), min3(a.z, b.z, c.z));
    const Vec3 bmax = v3(max3(a.x, b.x, c.x), max3(a.y, b.y, c.y), max3(a.z, b.z, c.z));
    return plane(v3(1, 0, 0), bmax, extent.x) && plane(v3(-1, 0, 0), bmin, extent.x) &&
           plane(v3(0, 1, 0), bmax, extent.y) && plane(v3(0, -1, 0), bmin, extent.y) &&
           plane(v3(0, 0, 1), bmax, extent.z) && plane(v3(0, 0, -1), bmin, extent.z);
}

// Ordinary box trace: the ray parameter interval is clipped against each
// plane and the last limiting plane gives the normal.
bool sweep_triangle(const Vec3& start, const Vec3& dir, const Vec3& extent, const Vec3& a,
                    const Vec3& b, const Vec3& c, const Vec3& normal, float max_time, float* t,
                    Vec3* hit_normal, bool box_axes) {
    float t0 = 0.0f, t1 = max_time;
    Vec3 cut = normal;
    float nearest_distance = 1e30f;
    Vec3 nearest_normal = normal;
    auto clip = [&](const Vec3& n, const Vec3& anchor, float support) {
        const float denom = dot(n, dir);
        const float dist = dot(n, anchor) + support - dot(n, start);
        if (dist < nearest_distance) {
            nearest_distance = dist;
            nearest_normal = n;
        }
        if (std::fabs(denom) < 1e-9f) return dist >= -1e-6f;
        const float tt = dist / denom;
        if (denom < 0.0f) {
            if (tt > t0) {
                t0 = tt;
                cut = n;
            }
        } else {
            if (tt < t1) t1 = tt;
        }
        return t0 <= t1;
    };
    if (!expanded_triangle_planes(extent, a, b, c, normal, clip, box_axes)) return false;
    if (t0 > t1 || t1 < 0.0f || t0 > max_time) return false;
    if (t0 == 0.f) {
        // An initial overlap has no entering plane. Its triangle normal can
        // oppose an escape through an edge of the expanded triangle. Use the
        // nearest Minkowski boundary, and allow motion out of that boundary.
        const float exit_speed = dot(nearest_normal, dir);
        if (std::fabs(normal.z) < kWalkableFaceZ && nearest_distance <= kBoundarySlack &&
            exit_speed >= -kGrazeFraction * std::max(length(dir), 1e-3f))
            return false;
        if (exit_speed > 0.f) return false;
        // Tangency to an edge is not an exit: the move may still enter the
        // face at a corner. Retain the face normal in that case.
        if (exit_speed < 0.f) cut = nearest_normal;
    }
    *t = std::max(t0, 0.0f);
    *hit_normal = length(cut) > 0.5f ? cut : normal;
    return true;
}

// Retail kDOP swept box: retain both ends of the interval so an overlap
// can be classified using its actual exit axis rather than the face winding.
bool retail_sweep_triangle(const Vec3& start, const Vec3& dir, const Vec3& extent,
                           const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& normal,
                           float* time, Vec3* hit_normal) {
    float enter = -INFINITY, leave = INFINITY;
    float nearest = INFINITY;
    Vec3 entry_normal = normal, exit_normal = normal, close_normal = normal;
    bool close_parallel = false;
    auto clip = [&](const Vec3& plane, const Vec3& anchor, float support) {
        const float gap = dot(plane, sub(anchor, start)) + support;
        const float speed = dot(plane, dir);
        const bool parallel = std::fabs(speed) < 1e-8f;
        if (gap < nearest) {
            nearest = gap;
            close_normal = plane;
            close_parallel = parallel;
        }
        if (parallel) return gap >= 0.f;
        const float t = gap / speed;
        if (speed < 0.f && t > enter) {
            enter = t;
            entry_normal = plane;
        } else if (speed > 0.f && t < leave) {
            leave = t;
            exit_normal = plane;
        }
        return enter <= leave && leave >= 0.f && enter < 1.f;
    };
    if (!expanded_triangle_planes(extent, a, b, c, normal, clip)) return false;
    const auto kind = retail_kdop_entry(enter, leave, dot(exit_normal, dir), close_parallel);
    if (kind == KdopEntry::Reject) return false;
    auto chosen = kind == KdopEntry::EntryAxis ? entry_normal :
                  kind == KdopEntry::CloseAxis ? close_normal : entry_normal;
    if (dot(chosen, dir) > 0.f) chosen = mul(chosen, -1.f);
    *time = std::max(enter, 0.f);
    *hit_normal = chosen;
    return true;
}

// Blocking sweep of a pawn move (docs/MOVEMENT.md). The decision uses
// positions relative to the start, so it does not lose precision far from the
// origin, and the unrounded `motion` the pawn asked for. A plane stops the
// move only if the box would end more than `slack` deeper in it than it
// starts, or deeper than kContactSkin at all. A start already deeper than the
// skin may only leave through its nearest plane.
bool blocking_sweep(const Vec3& start, const Vec3& motion, const Vec3& extent,
                    const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& normal, float slack,
                    float* t, Vec3* hit_normal, float* depth, bool box_axes) {
    float enter = 0.0f, leave = 1.0f;       // of the blocked region, in move fractions
    float nearest = -1e30f, nearest_speed = 0.0f, face = 0.0f;
    Vec3 nearest_normal = normal;
    // The hull test of the PC: when the box is behind every plane.
    float entry = -1e30f;
    Vec3 entry_normal{};
    // Only the front, last limiting and horizontal planes survive
    // clipping. Keep those three instead of writing every edge to a stack array.
    bool limiting = false;
    struct Plane {
        Vec3 normal;
        float clearance, speed;
    } front{}, last{}, horizontal{};
    bool first = true;
    bool near_side = false;
    auto decide = [&](const Vec3& n, const Vec3& anchor, float support, Plane* save = nullptr) {
        // Positive clearance: the box starts that far outside this plane.
        const float clearance = dot(n, sub(start, anchor)) - support;
        const float speed = dot(n, motion);
        if (first) {
            first = false;
            face = clearance;
            front = {n, clearance, speed};
        }
        if (box_axes && save != &horizontal && speed < 0.f && clearance / -speed > entry) {
            entry = clearance / -speed;
            entry_normal = n;
        }
        if (clearance > nearest) {
            nearest = clearance;
            nearest_speed = speed;
            nearest_normal = n;
        }
        const float limit = clearance >= 0.0f ? slack : std::min(kContactSkin, slack - clearance);
        const float room = clearance + limit;
        if (speed < 0.0f) {
            const float tt = room / -speed;
            if (tt > enter) {
                enter = tt;
                limiting = true;
                last = {n, clearance, speed};
            }
        } else if (speed > 0.0f) {
            const float tt = -room / speed;
            if (tt < leave) leave = tt;
        } else if (room >= 0.0f) {
            // FKConvexElem::LineCheck (GOG 0xdd1d99) clips a parallel
            // axis against the actual interval. Shrinking it by the skin
            // loses the tread when one tick barely clears the riser.
            // Keep the ride slack so a flush wall hit cannot turn into
            // a landing on the subsequent vertical slide.
            const bool drop = box_axes && slack == kRideSlack && motion.z < 0.f &&
                              motion.x == 0.f && motion.y == 0.f && normal.z > 0.f;
            if (!drop || clearance >= -slack) return false;
            near_side = true;
        }
        if (save) *save = {n, clearance, speed};
        return enter < leave;
    };
    if (!expanded_triangle_planes(extent, a, b, c, normal, decide, box_axes)) return false;
    // The face plane is measured at the corner of the box that leans into it.
    // A wall that stops short of that corner is nearer on paper than in fact,
    // by its tilt times the overhang. The same normal laid flat is also a
    // bound of the grown triangle, and it measures such a wall at the box's
    // side. It takes part in the decision only.
    const float flat = normal.x * normal.x + normal.y * normal.y;
    if (flat > 1e-6f) {
        const Vec3 side = normalize(v3(normal.x, normal.y, 0.0f));
        const float da = 0.f, db = dot(side, sub(b, a)), dc = dot(side, sub(c, a));
        const Vec3& anchor = da >= db && da >= dc ? a : db >= dc ? b : c;
        if (!decide(side, anchor,
                    std::fabs(extent.x * side.x) + std::fabs(extent.y * side.y), &horizontal))
            return false;
    }
    // At the edge of a sloping plank a box corner can be below the
    // infinite face but exactly on a bevel. Check approach from above
    // against the nearest separating plane once every axis is available.
    if (near_side && (nearest < -slack || nearest_speed >= 0.f)) return false;
    // A deeply overlapping box already exceeds the entire contact allowance.
    // Even a very small inward component must block on every tick. Correct
    // towards the nearest boundary by at most one recovery step per sweep.
    if (nearest < -2.0f * kContactSkin) {
        if (nearest_speed >= 0.0f) return false;
        *t = 0.0f;
        *hit_normal = nearest_normal;
        *depth = -nearest;
        return true;
    }
    if (nearest < -kContactSkin && nearest_speed > 0.0f) return false;
    // Where the box stops and on which plane. The move becomes blocked at the
    // limiting plane, so the box stops where it touches that one. If it heads
    // into the triangle's own face and is on it by then, or reaches it before
    // the move is blocked, the face is the surface: an edge of the grown
    // triangle, such as the seam between two triangles of one wall, only
    // counts beside the face. How far the box is into the face is the lesser
    // of the two measures of it. A start deeper than the skin has no limiting
    // plane: its nearest plane is the one pushed into, and a move along that
    // plane still enters through the face.
    const bool edge = nearest_speed < 0.0f;
    Vec3 stop = edge ? nearest_normal : normal;
    float when = 0.0f, inside = edge ? -nearest : -face;
    if (limiting) {
        stop = last.normal;
        when = last.clearance > 0.0f ? last.clearance / -last.speed : 0.0f;
        inside = -(last.clearance + last.speed * when);
    }
    if (front.speed < 0.0f) {
        const float reach = std::max(when, front.clearance / -front.speed);
        float on_face = front.clearance + front.speed * reach;
        // FKConvexElem::LineCheck (GOG 0xdd26be) has no such second measure of
        // a face. With it the top of a hull that leans by a hair passes for
        // the side it shares an edge with, and a leaning side for its corner.
        if (!box_axes && flat > 1e-6f)
            on_face = std::max(on_face, horizontal.clearance + horizontal.speed * reach);
        // A horizontal move can start on that same bevel. Promoting
        // the adjacent, steeper face through the whole skin turns a
        // supported box into a wall hit on the very next step.
        const bool on_bevel = box_axes && slack == kRideSlack && motion.z == 0.f &&
                              when == 0.f && stop.z > 0.f && stop.z > normal.z &&
                              std::fabs(nearest) <= slack;
        if (on_face >= -(on_bevel ? slack : 2.0f * kContactSkin)) {
            stop = front.normal;
            when = reach;
            inside = -on_face;
        }
    }
    // FKConvexElem::LineCheck keeps the last plane the box crosses on its way
    // in. Without this the underside of a hull at the height of the feet
    // answered as a floor for a box that was still beside it.
    if (box_axes && when < entry) {
        when = entry;
        stop = entry_normal;
    }
    *t = when;
    *hit_normal = stop;
    *depth = when == 0.0f && inside > 0.5f * kContactSkin && inside <= 2.0f * kContactSkin
                 ? inside
                 : 0.0f;
    return true;
}

// The triangles of one convex hull or brush, found from one of them. The cook
// writes them one hull after the other, so a hull ends when all its edges have
// two faces.
struct SolidHull {
    std::vector<std::array<uint16_t, 3>> faces;
    std::vector<uint32_t> run;
    std::vector<std::array<uint16_t, 2>> open;
    uint32_t first = 0, end = 0;  // ordinals

    bool find(const alc3::Triangle* triangles, uint32_t count, uint8_t source, uint32_t ordinal) {
        // Keep only indices. No address in the scratch may outlive a level.
        run.assign(count, UINT32_MAX);
        for (uint32_t i = 0; i < count; ++i)
            if (triangles[i].source == source && triangles[i].ordinal < count) run[triangles[i].ordinal] = i;
        open.clear();
        faces.clear();
        first = end = 0;
        for (uint32_t i = 0; i < count; ++i) {
            if (run[i] == UINT32_MAX) continue;
            const auto* corner = triangles[run[i]].vertex;
            if (faces.empty()) first = i;
            faces.push_back({corner[0], corner[1], corner[2]});
            for (int k = 0; k < 3; ++k) {
                const std::array<uint16_t, 2> edge{std::min(corner[k], corner[(k + 1) % 3]),
                                                   std::max(corner[k], corner[(k + 1) % 3])};
                const auto other = std::find(open.begin(), open.end(), edge);
                if (other == open.end()) open.push_back(edge);
                else { *other = open.back(); open.pop_back(); }
            }
            if (!open.empty()) continue;
            end = i + 1;
            if (ordinal < end) return ordinal >= first;
            faces.clear();
        }
        return false;
    }
};

// FKConvexElem::LineCheck (GOG 0xdd2c84..0xdd2f3c): a box that starts inside a
// hull, past its middle, passes when it moves to the nearer side. The PC
// decides this once for the hull. One triangle of it cannot tell: it would
// open while its neighbour still holds the box.
bool leaves_hull(const SolidHull& hull, const alc3::Instance& in, const Vec3* positions,
                 const Vec3& start, const Vec3& motion, const Vec3& extent,
                 std::vector<std::array<Vec3, 3>>& faces) {
    faces.clear();
    faces.reserve(hull.faces.size());
    for (const auto& f : hull.faces)
        faces.push_back({sub(in.world(positions[f[0]]), start), sub(in.world(positions[f[1]]), start),
                         sub(in.world(positions[f[2]]), start)});
    float enter = -1e30f, leave = 1e30f;
    Vec3 out{};
    const auto axis = [&](const Vec3& n, const Vec3* face = nullptr) {
        float low = 1e30f, high = -1e30f;
        for (const auto& f : faces)
            for (const auto& corner : f) {
                const float at = dot(n, corner);
                low = std::min(low, at);
                high = std::max(high, at);
            }
        // A brush can be hollow or bent. The PC cuts those into pieces that we do not have.
        if (face && std::min(high - dot(n, *face), dot(n, *face) - low) > .25f) return false;
        const float reach = std::fabs(n.x) * extent.x + std::fabs(n.y) * extent.y + std::fabs(n.z) * extent.z;
        low -= reach;
        high += reach;
        // Not deep: an ordinary contact, whatever the rest of the hull says.
        if (low > -2.f * kContactSkin || high < 2.f * kContactSkin) return false;
        const float speed = dot(n, motion);
        if (std::fabs(speed) < 1e-8f) return true;
        enter = std::max(enter, (speed > 0.f ? low : high) / speed);
        const float away = (speed > 0.f ? high : low) / speed;
        if (away < leave) {
            leave = away;
            out = speed > 0.f ? n : mul(n, -1.f);
        }
        return true;
    };
    const Vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (const auto& n : axes)
        if (!axis(n)) return false;
    for (const auto& f : faces) {
        const Vec3 n = cross(sub(f[1], f[0]), sub(f[2], f[0]));
        if (dot(n, n) > 1e-6f && !axis(normalize(n), &f[0])) return false;
    }
    for (const auto& f : faces)
        for (int k = 0; k < 3; ++k) {
            const Vec3 edge = normalize(sub(f[(k + 1) % 3], f[k]));
            for (const auto& a : axes) {
                const Vec3 n = cross(a, edge);
                if (dot(n, n) >= 1e-4f && !axis(normalize(n))) return false;
            }
        }
    return -enter > leave && dot(motion, out) > .9f * length(motion);
}

bool sweep_triangle(const Vec3& start, const Vec3& dir, const Vec3& extent, const Vec3& a,
                    const Vec3& b, const Vec3& c, const Vec3& normal, float max_time,
                    SweepContact contact, const Vec3& motion, float* t, Vec3* hit_normal,
                    float* depth, bool box_axes = false) {
    *depth = 0.0f;
    if (contact != SweepContact::Any)
        return blocking_sweep(start, motion, extent, a, b, c, normal,
                              contact == SweepContact::Blocking ? kRideSlack : kContactSkin, t,
                              hit_normal, depth, box_axes);
    return sweep_triangle(start, dir, extent, a, b, c, normal, max_time, t, hit_normal, box_axes);
}

bool triangle_box_overlap(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& center,
                          const Vec3& half) {
    const Vec3 v0 = sub(a, center), v1 = sub(b, center), v2 = sub(c, center);
    const Vec3 e0 = sub(v1, v0), e1 = sub(v2, v1), e2 = sub(v0, v2);
    const Vec3 verts[3] = {v0, v1, v2};
    for (int axis = 0; axis < 3; ++axis) {
        const float lo = axis == 0 ? std::min(v0.x, std::min(v1.x, v2.x))
                        : axis == 1 ? std::min(v0.y, std::min(v1.y, v2.y))
                                    : std::min(v0.z, std::min(v1.z, v2.z));
        const float hi = axis == 0 ? std::max(v0.x, std::max(v1.x, v2.x))
                        : axis == 1 ? std::max(v0.y, std::max(v1.y, v2.y))
                                    : std::max(v0.z, std::max(v1.z, v2.z));
        const float h = axis == 0 ? half.x : axis == 1 ? half.y : half.z;
        if (lo > h || hi < -h) return false;
    }
    const Vec3 n = cross(e0, e1);
    const float d = dot(n, v0);
    const float r = half.x * std::fabs(n.x) + half.y * std::fabs(n.y) + half.z * std::fabs(n.z);
    if (std::fabs(d) > r) return false;
    const Vec3 edges[3] = {e0, e1, e2};
    const Vec3 axes[3] = {v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1)};
    for (const Vec3& e : edges) {
        for (const Vec3& axis : axes) {
            const Vec3 sep = cross(e, axis);
            if (length(sep) < 1e-12f) continue;
            float p0 = dot(sep, verts[0]), p1 = dot(sep, verts[1]), p2 = dot(sep, verts[2]);
            const float lo = std::min(p0, std::min(p1, p2));
            const float hi = std::max(p0, std::max(p1, p2));
            const float rr = half.x * std::fabs(sep.x) + half.y * std::fabs(sep.y) +
                             half.z * std::fabs(sep.z);
            if (lo > rr || hi < -rr) return false;
        }
    }
    return true;
}

}  // namespace

namespace {
template <bool RootChecked = false, class Bounds, class Test, class Leaf>
bool visit_alc3(const alc3::Node* nodes, Bounds bounds, Test intersects, Leaf leaf) {
    // The loader checks depth and the depth-first child layout.
    uint32_t stack[64];
    size_t pending = 0;
    uint32_t current = 0;
    for (;;) {
        const alc3::Node& node = nodes[current];
        if ((RootChecked && current == 0) || intersects(bounds(node.box))) {
            if (!node.count()) {
                stack[pending++] = node.index();
                ++current;
                continue;
            }
            if (leaf(node.index(), node.count())) return true;
        }
        if (!pending) return false;
        current = stack[--pending];
    }
}
}

template<class Project>
const CollisionGeometry::SweepCache::Leaves* CollisionGeometry::SweepCache::candidates(
    uint32_t index, const alc3::Node* nodes, Project project,
    const Vec3& start, const Vec3& dir, const Vec3& extent) {
    // Only a validated short-sweep window reaches here. Keep the two-unit
    // rounding margin of LevelCollisionWorld::nearby for the separate
    // start, requested delta and extent operations in the kernel.
    constexpr Vec3 span{64, 64, 144};
    const Vec3 reach{std::abs(dir.x) + extent.x, std::abs(dir.y) + extent.y,
                     std::abs(dir.z) + extent.z};
    if (reach.x > span.x - 2 || reach.y > span.y - 2 || reach.z > span.z - 2) return nullptr;
    for (const auto& set : nearby) {
        if (set.instance == index &&
            std::abs(start.x - set.center.x) + reach.x <= span.x - 2 &&
            std::abs(start.y - set.center.y) + reach.y <= span.y - 2 &&
            std::abs(start.z - set.center.z) + reach.z <= span.z - 2)
            return &set;
    }

    auto& set = nearby[next++ % std::size(nearby)];
    set.instance = index;
    set.center = start;
    set.count = 0;
    const Vec3 lo = sub(start, span), hi = add(start, span);
    alc3::Box projected{};
    // Only internal roots use this path. The bounds callback runs just
    // before each leaf, in original DFS order. Remember overflow so a
    // dense window always falls back without trying to refill every time.
    visit_alc3<true>(nodes, project, [&](const alc3::Box& box) {
        projected = box;
        return box.lo.x <= hi.x && box.hi.x >= lo.x &&
               box.lo.y <= hi.y && box.hi.y >= lo.y &&
               box.lo.z <= hi.z && box.hi.z >= lo.z;
    }, [&](uint32_t first, uint32_t count) {
        if (++set.count > std::size(set.nodes)) return true;
        set.nodes[set.count - 1] = {projected, first | (count << alc3::kCountShift)};
        return false;
    });
    return &set;
}

// Every accepted short sweep fits two units inside the window. Keep
// boundary triangles, including ray hits within barycentric tolerance.
bool alc3::WindowClip::touches(Vec3 center, Vec3 span, Vec3 a, Vec3 b, Vec3 c) {
    const Vec3 lo{std::min({a.x,b.x,c.x}), std::min({a.y,b.y,c.y}), std::min({a.z,b.z,c.z})};
    const Vec3 hi{std::max({a.x,b.x,c.x}), std::max({a.y,b.y,c.y}), std::max({a.z,b.z,c.z})};
    const float pad = 2.e-5f * std::max({hi.x-lo.x, hi.y-lo.y, hi.z-lo.z});
    if (lo.x-pad > center.x+span.x || hi.x+pad < center.x-span.x ||
        lo.y-pad > center.y+span.y || hi.y+pad < center.y-span.y ||
        lo.z-pad > center.z+span.z || hi.z+pad < center.z-span.z) return false;
    const Vec3 ab = sub(b,a), ac = sub(c,a), offset = sub(center,a);
    const Vec3 n = cross(ab,ac);
    const float reach = std::fabs(n.x)*span.x + std::fabs(n.y)*span.y + std::fabs(n.z)*span.z;
    // Nearly parallel edges can cancel most of the cross product. Bound
    // roundoff from the edge lengths before cancellation, then project it
    // onto the center offset. Leave uncertain planes to the exact kernel.
    auto magnitude = [](Vec3 v) {
        return std::max({std::fabs(v.x), std::fabs(v.y), std::fabs(v.z)});
    };
    const float error = 1.e-6f * magnitude(ab) * magnitude(ac);
    const float slack = error * (std::fabs(offset.x) + std::fabs(offset.y) + std::fabs(offset.z));
    return !(std::fabs(dot(n,offset)) > reach + slack);
}

void alc3::WindowClip::build(Slot& slot, const View& view, const Instance& in) {
    const auto& part = view.parts[in.mesh()];
    const auto* positions = part.vertices;
    const size_t first = leaves.size();
    const size_t limit = std::min(capacity, first + per_mesh);
    const Vec3 lo = sub(center, span), hi = add(center, span);
    Box projected{};
    const bool overflow = visit_alc3(part.nodes,
        [&](const Box& box) { return in.project(box); },
        [&](const Box& box) {
            projected = box;
            return box.lo.x <= hi.x && box.hi.x >= lo.x && box.lo.y <= hi.y &&
                   box.hi.y >= lo.y && box.lo.z <= hi.z && box.hi.z >= lo.z;
        }, [&](uint32_t at, uint32_t n) {
            uint8_t mask = 0;
            for (uint32_t j = 0; j < n; ++j) {
                const auto& tri = part.triangles[at + j];
                if (touches(center, span, in.world(positions[tri.vertex[0]]),
                            in.world(positions[tri.vertex[1]]), in.world(positions[tri.vertex[2]])))
                    mask |= uint8_t(1u << j);
            }
            if (!mask) return false;
            if (leaves.size() == limit) return true;
            leaves.push_back({{projected, at | (n << kCountShift)}, mask});
            return false;
        });
    if (overflow) {
        leaves.resize(first);
        slot.state = State::Traverse;
    } else {
        slot = {uint16_t(first), uint8_t(leaves.size() - first), State::Clipped};
    }
}

bool CollisionGeometry::nearby_instances(const Vec3& center, const Vec3& span, uint32_t* indices,
                                         size_t capacity, size_t& count, bool& visit) const {
    if (!instanced_) return false;
    const auto& view = *instanced_;
    const Vec3 lo = sub(center, span), hi = add(center, span);
    auto overlaps = [&](const alc3::Box& box) {
        return box.lo.x <= hi.x && box.hi.x >= lo.x && box.lo.y <= hi.y && box.hi.y >= lo.y &&
               box.lo.z <= hi.z && box.hi.z >= lo.z;
    };
    count = 0;
    // Preserve TLAS traversal order, including for coincident surfaces.
    if (view.instance_count && visit_alc3(view.tlas, [](const alc3::Box& box) { return box; }, overlaps,
            [&](uint32_t first, uint32_t n) {
                for (uint32_t i = first; i < first + n; ++i) {
                    const uint32_t index = view.order[i];
                    if (!instanced_mover_mask_.empty() && instanced_mover_mask_[index]) continue;
                    if (!overlaps(view.instances[index].box)) continue;
                    if (count == capacity) return true;
                    indices[count++] = index;
                }
                return false;
            })) return false;
    visit = count || view.tile_count || !instanced_movers_.empty() || !moving_brushes_.empty() ||
            !replacement_meshes_.empty() || (view.solids && view.solids->leaves && overlaps(view.bsp_box));
    return true;
}

size_t CollisionGeometry::count_touching(const Vec3& lo, const Vec3& hi, size_t enough) const {
    size_t count = 0;
    if (!instanced_ || !instanced_->instance_count) return 0;
    const auto& view = *instanced_;
    // The bounds of a component are one unit wider than the thing (0x00be6e9d).
    const alc3::Box cell{sub(lo, {1, 1, 1}), add(hi, {1, 1, 1})};
    const auto touches = [&](const alc3::Box& box) {
        return box.lo.x <= cell.hi.x && box.hi.x >= cell.lo.x && box.lo.y <= cell.hi.y && box.hi.y >= cell.lo.y &&
               box.lo.z <= cell.hi.z && box.hi.z >= cell.lo.z;
    };
    visit_alc3(view.tlas, [](const alc3::Box& box) { return box; }, touches, [&](uint32_t first, uint32_t n) {
        for (uint32_t i = first; i < first + n; ++i) {
            const auto& in = view.instances[view.order[i]];
            count += !in.spare() && touches(in.box);
        }
        return count >= enough;
    });
    return count;
}

// The first placement that carries each component. Built when the groups have their objects.
void CollisionGeometry::index_components() {
    auto& all = component_places_;
    all.clear();
    if (!instanced_) return;
    const auto& view = *instanced_;
    for (uint32_t i = 0; i < view.instance_count; ++i)
        for (const uint32_t id : view.instances[i].groups)
            if (id != alc3::kNoGroup && level_groups_[id].component) all.push_back({level_groups_[id].component, i});
    std::sort(all.begin(), all.end(), [](const ComponentPlace& a, const ComponentPlace& b) {
        return a.component != b.component ? std::less<>()(a.component, b.component) : a.instance < b.instance;
    });
    all.erase(std::unique(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.component == b.component; }), all.end());
    all.shrink_to_fit();
#if ME_HOST_CHECKS
    static const bool report = std::getenv("ME_COMPONENT_INDEX_CHECK") != nullptr;
    if (!report) return;
    const size_t compared = check_components();
    if (!compared) std::abort();
    std::fprintf(stderr, "component index: %u components as the scan, %u placements, %u entries\n", unsigned(compared), view.instance_count, unsigned(all.size()));
#endif
}

// Groups lost their component. The first placement of one that stays can only move forward.
void CollisionGeometry::forget_components(const ObjectSet& removed) {
    if (!instanced_) return;
    size_t kept = 0;
    for (auto place : component_places_) {
        if (removed.count(place.component)) continue;  // no scan of the whole level for each one that left
        place.instance = scan_component(place.component, place.instance);
        if (place.instance != UINT32_MAX) component_places_[kept++] = place;
    }
    component_places_.resize(kept);
}

uint32_t CollisionGeometry::scan_component(const Object* component, uint32_t from) const {
    for (uint32_t i = from; i < instanced_->instance_count; ++i)
        for (const uint32_t id : instanced_->instances[i].groups)
            if (id != alc3::kNoGroup && level_groups_[id].component == component) return i;
    return UINT32_MAX;
}

uint32_t CollisionGeometry::component_instance(const Object* component) const {
    if (component_index_slow) return scan_component(component);
    const auto at = std::lower_bound(component_places_.begin(), component_places_.end(), component,
                                     [](const ComponentPlace& a, const Object* b) { return std::less<>()(a.component, b); });
    const uint32_t found = at != component_places_.end() && at->component == component ? at->instance : UINT32_MAX;
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_COMPONENT_INDEX_CHECK") != nullptr;
    if (check && found != scan_component(component)) {
        std::fprintf(stderr, "component index: differs from the scan\n");
        std::abort();
    }
#endif
    return found;
}

std::vector<const Object*> CollisionGeometry::components() const {
    std::vector<const Object*> all;
    for (size_t i = 0; level_block_ && i < stats_.groups; ++i)
        if (level_groups_[i].component) all.push_back(level_groups_[i].component);
    return all;
}

size_t CollisionGeometry::check_components(const std::vector<const Object*>& also) const {
    if (!instanced_) return 0;
    auto asked = components();
    // The address of this geometry is that of no object.
    asked.push_back(reinterpret_cast<const Object*>(this));
    asked.insert(asked.end(), also.begin(), also.end());
    const bool slow = component_index_slow;
    bool same = true;
    for (const auto* component : asked) {
        OctreeThing now{}, before{};
        component_index_slow = false;
        const bool found = octree_thing(component, &now);
        component_index_slow = true;
        const bool scanned = octree_thing(component, &before);
        same &= found == scanned && std::memcmp(&now.lo, &before.lo, sizeof now.lo) == 0 && std::memcmp(&now.hi, &before.hi, sizeof now.hi) == 0 &&
                now.order == before.order && now.moves == before.moves;
    }
    component_index_slow = slow;
    return same ? asked.size() : 0;
}

bool CollisionGeometry::octree_thing(const Object* component, OctreeThing* out) const {
    if (!instanced_ || !component) return false;
    // The first placement can be a mesh that the actor does not wear: the next one of it is asked then.
    uint32_t i = component_instance(component);
    while (i != UINT32_MAX && !instanced_mover(i) && !instanced_mover_mask_.empty() && instanced_mover_mask_[i]) i = scan_component(component, i + 1);
    if (i == UINT32_MAX) return false;
    const auto* mover = instanced_mover(i);
    const alc3::Box box = mover ? live_instance(*mover).box : instanced_->instances[i].box;
    *out = {sub(box.lo, {1, 1, 1}), add(box.hi, {1, 1, 1}), i < actor_order_.size() ? actor_order_[i] : i, mover != nullptr};
    return true;
}

// ULevel::Actors: the level itself, how many, one reference each. It is the order in which the actors get their components.
void CollisionGeometry::read_actor_order(const Linker& lk) {
    actor_order_.clear();
    if (!instanced_ || !instanced_->solids) return;
    const Package* package = nullptr;
    for (uint32_t i = 0; i < stats_.groups && !package; ++i)
        if (level_groups_[i].actor) package = level_groups_[i].actor->package;
    if (!package) return;
    for (size_t i = 0; i < package->exports().size(); ++i) {
        const Object* level = lk.resolve(package, int32_t(i) + 1);
        if (!level || !class_named(level, "Level")) continue;
        BodyTags tags;
        if (!parse_body_tags(*package, i, level, &tags, false)) return;
        std::vector<uint8_t> room;
        const auto part = [&](size_t at, size_t size) -> const uint8_t* {
            if (in_range(at, size, tags.size)) return tags.data + at;
            room.resize(size);
            return package->read_range(uint64_t(package->exports()[i].serial_offset) + at, room.data(), size) ? room.data() : nullptr;
        };
        int32_t head[2];
        const uint8_t* from = part(tags.end, sizeof head);
        if (!from) return;
        std::memcpy(head, from, sizeof head);
        if (head[1] <= 0 || head[1] >= UINT16_MAX || !(from = part(tags.end + sizeof head, size_t(head[1]) * 4))) return;
        std::vector<std::pair<const Object*, uint16_t>> places;
        for (int32_t k = 0; k < head[1]; ++k) {
            int32_t reference;
            std::memcpy(&reference, from + size_t(k) * 4, 4);
            if (const Object* actor = lk.resolve(package, reference)) places.emplace_back(actor, uint16_t(k));
        }
        std::sort(places.begin(), places.end());
        actor_order_.assign(instanced_->instance_count, UINT16_MAX);
        for (uint32_t k = 0; k < instanced_->instance_count; ++k)
            for (const uint32_t id : instanced_->instances[k].groups) {
                if (id == alc3::kNoGroup) continue;
                const Object* actor = level_groups_[id].actor;
                const auto at = std::lower_bound(places.begin(), places.end(), std::make_pair(actor, uint16_t(0)));
                if (at != places.end() && at->first == actor) actor_order_[k] = at->second;
                break;
            }
        return;
    }
}

bool CollisionGeometry::bind_instanced_movers(uint32_t& index, uint64_t deadline) {
    mover_list_.mark = 0;
    if (!index) {
        mover_window_.batch = 0;
        sweep_cache_.reset();
        instanced_movers_.clear();
    mover_rows_.clear();
    mover_rests_.clear();
    mover_batches_.clear();
        instanced_mover_mask_.clear();
        spare_movers_.clear();
        mesh_choices_.clear();
    }
    if (!instanced_) return true;
    const auto start = index;
    for (; index < instanced_->instance_count; ++index) {
        if (deadline && index != start && index % 32 == 0 && step_watch.mark("movers") >= deadline) return false;
        const auto& instance = instanced_->instances[index];
        // Identity placements can be baked world-space runs with no local
        // mesh. Local placements retain coordinates suitable for a new pose.
        if (instance.identity()) continue;
        if (instance.spare()) {
            // Never solid by itself, whatever its actor is.
            if (instanced_mover_mask_.empty()) instanced_mover_mask_.resize(instanced_->instance_count);
            instanced_mover_mask_[index] = true;
            for (const uint32_t id : instance.groups)
                if (id != alc3::kNoGroup) {
                    if (level_groups_[id].component) spare_movers_.push_back({level_groups_[id].component, instance.spare(), index});
                    break;
                }
            continue;
        }
        add_mover(index, instanced_movers_.size());
    }
    // The first placement of the movers that have others.
    for (size_t i = 0, count = spare_movers_.size(); i < count; ++i) {
        auto* component = spare_movers_[i].component;
        if (i && spare_movers_[i - 1].component == component) continue;
        for (const auto& mover : instanced_movers_)
            if (mover.component == component) spare_movers_.push_back({component, 0, mover.index});
    }
    return true;
}

// Puts the placement at `at` in the list when its actor is a mover.
bool CollisionGeometry::add_mover(uint32_t index, size_t at) {
    const auto& instance = instanced_->instances[index];
    for (const uint32_t id : instance.groups) {
        if (id == alc3::kNoGroup) continue;
        const auto& group = level_groups_[id];
        if (!group.component || !class_named(group.actor, "DynamicSMActor")) return false;
        if (instanced_mover_mask_.empty()) instanced_mover_mask_.resize(instanced_->instance_count);
        instanced_mover_mask_[index] = true;
        InstancedMover mover(index, group.actor, group.component);
        // Only hoist a gate common to every source of this placement.
        // Keep the property binding, never the current bool value.
        mover.shared_collision.bind(group.actor_collision);
        for (const uint32_t other : instance.groups) {
            if (other == alc3::kNoGroup) continue;
            const auto& g = level_groups_[other];
            if (g.actor != group.actor || g.actor_collision != group.actor_collision)
                mover.shared_collision = {};
        }
        const auto place = ptrdiff_t(at);
        mover_rows_.insert(mover_rows_.begin() + place, {mover.actor, mover.component, nullptr, mover.shared_collision, {}, {}});
        mover_batches_.insert(mover_batches_.begin() + place, 0);
        instanced_movers_.insert(instanced_movers_.begin() + place, std::move(mover));
        mover_marks_ &= group.component->outer == group.actor;
        return true;
    }
    return false;
}

void CollisionGeometry::drop_mover(size_t at) {
    const auto place = ptrdiff_t(at);
    instanced_movers_.erase(instanced_movers_.begin() + place);
    mover_rows_.erase(mover_rows_.begin() + place);
    mover_batches_.erase(mover_batches_.begin() + place);
}

// Kismet can have changed a mesh before the collision of its level came in.
void CollisionGeometry::wear_present_meshes(Linker& lk) {
    if (spare_movers_.empty()) return;
    const auto* first = spare_movers_.front().component;
    if (!first || !first->outer) return;
    const auto* package = first->outer->package;
    for (size_t i = 0; i < lk.packages().size(); ++i)
        if (lk.packages()[i].get() == package) me::add_mesh_choices(lk.package_exports(i), mesh_choices_);
    std::vector<Object*> components;
    for (auto& spare : spare_movers_) {
        if (spare.number || !spare.component->outer) continue;
        components.push_back(spare.component);
        const auto* mesh = prop_object(spare.component, "StaticMesh");
        const auto& list = mesh_choices_[spare.component->outer];
        if (std::find(list.begin(), list.end(), mesh) == list.end()) spare.own = mesh;
    }
    for (auto* component : components) wear_mesh(component);
}

bool CollisionGeometry::wear_mesh(Object* component) {
    const auto known = std::find_if(spare_movers_.begin(), spare_movers_.end(), [&](const auto& s) { return s.component == component; });
    const auto worn = std::find_if(instanced_movers_.begin(), instanced_movers_.end(), [&](const auto& m) { return m.component == component; });
    // Without a spare placement: not a mover, one that never collides, or an image of an older cook.
    if (known == spare_movers_.end()) return worn == instanced_movers_.end();
    const auto* mesh = prop_object(component, "StaticMesh");
    uint32_t number = 0;
    if (mesh) {
        const auto& list = mesh_choices_[component->outer];
        const auto at = std::find(list.begin(), list.end(), mesh);
        if (at != list.end()) {
            number = uint32_t(at - list.begin()) + 1;
        } else {
            // No choice of Kismet: the mesh of the package comes back, or one that the cook does not know. A mover whose own
            // mesh was never seen here had a choice of Kismet on from the start.
            for (const auto& spare : spare_movers_)
                if (spare.component == component && !spare.number && spare.own && spare.own != mesh) return false;
        }
    }
    uint32_t next = UINT32_MAX;
    if (mesh)
        for (const auto& spare : spare_movers_)
            if (spare.component == component && spare.number == number) next = spare.index;
    if (worn != instanced_movers_.end()) {
        if (worn->index == next) return true;
        drop_mover(size_t(worn - instanced_movers_.begin()));
    }
    clear_sweep_cache();
    if (next == UINT32_MAX) return true;
    const auto place = std::lower_bound(instanced_movers_.begin(), instanced_movers_.end(), next,
                                        [](const InstancedMover& mover, uint32_t key) { return mover.index < key; });
    return add_mover(next, size_t(place - instanced_movers_.begin()));
}

// The first query after a store into a mover reads all of them.
void CollisionGeometry::read_movers() const {
    mover_list_.mark = 0;
    mover_list_.movers.clear();
    for (size_t i = 0; i < instanced_movers_.size(); ++i) {
        const auto& row = mover_rows_[i];
        if (!row.shared_collision.read(row.actor, true)) continue;
        const auto& mover = instanced_movers_[i];
        if (!row.unmoved()) live_instance(mover);
        mover_list_.movers.push_back({row.rest ? row.box : mover.placed.box, uint32_t(i)});
    }
    mover_list_.mark = mover_mark;
}

// ME_CHECK_MOVER_MARK: read the movers again for each query that trusts the list.
void CollisionGeometry::check_mover_list() const {
#if ME_HOST_CHECKS
    static struct Audit {
        unsigned long long lists = 0, movers = 0, missed = 0;
        ~Audit() {
            if (lists) std::fprintf(stderr, "ME_CHECK_MOVER_MARK lists=%llu movers=%llu missed=%llu\n", lists, movers, missed);
        }
    } audit;
    ++audit.lists;
    const auto miss = [&](size_t i) {
        if (audit.missed++ < 20)
            std::fprintf(stderr, "a store the mover mark missed: %s\n", instanced_movers_[i].actor->path().c_str());
    };
    size_t next = 0;
    for (size_t i = 0; i < instanced_movers_.size(); ++i) {
        const auto& mover = instanced_movers_[i];
        const bool on = mover.shared_collision.read(mover.actor, true);
        const bool listed = next < mover_list_.movers.size() && mover_list_.movers[next].index == i;
        ++audit.movers;
        if (on != listed) miss(i);
        if (!listed) continue;
        const auto& near = mover_list_.movers[next++];
        const uint32_t before = mover.pose_id;
        live_instance(mover);
        if (on && (before != mover.pose_id || std::memcmp(&near.box, &mover.placed.box, sizeof near.box))) miss(i);
    }
#endif
}

const CollisionGeometry::InstancedMover* CollisionGeometry::instanced_mover(uint32_t index) const {
    const auto it = std::lower_bound(instanced_movers_.begin(), instanced_movers_.end(), index,
        [](const InstancedMover& mover, uint32_t key) { return mover.index < key; });
    return it != instanced_movers_.end() && it->index == index ? &*it : nullptr;
}

void CollisionGeometry::marked_geometry(uint8_t (*marks)(const Object*), std::vector<MarkedGeometry>& out) const {
    const auto anywhere = [&](const Object* actor) {
        if (const uint8_t m = marks(actor)) out.push_back({MarkedGeometry::Anywhere, m, 0, {}, {}});
    };
    if (instanced_) {
        const auto& view = *instanced_;
        for (uint32_t i = 0; i < view.instance_count; ++i) {
            if (!instanced_mover_mask_.empty() && instanced_mover_mask_[i]) continue;
            const auto& in = view.instances[i];
            uint8_t m = 0;
            for (const uint32_t id : in.groups)
                if (id != alc3::kNoGroup) m |= marks(level_groups_[id].actor);
            if (m) out.push_back({MarkedGeometry::Still, m, 0, in.box.lo, in.box.hi});
        }
        for (size_t i = 0; i < instanced_movers_.size(); ++i)
            if (const uint8_t m = marks(instanced_movers_[i].actor))
                out.push_back({MarkedGeometry::Mover, m, uint32_t(i), {}, {}});
        for (uint32_t i = 0; i < view.tile_count; ++i) anywhere(level_groups_[view.tiles[i].group].actor);
    } else {
        for (size_t i = 0; i < stats_.groups; ++i) anywhere(group_data()[i].actor);
    }
    for (const auto& brush : moving_brushes_) anywhere(brush->actor);
    for (const auto& mesh : replacement_meshes_) anywhere(mesh.first->outer);
}

bool CollisionGeometry::line_near(const MarkedGeometry& at, const Vec3& start, const Vec3& end) const {
    if (at.kind == MarkedGeometry::Anywhere) return true;
    Vec3 lo = at.lo, hi = at.hi;
    if (at.kind == MarkedGeometry::Mover) {
        const auto& mover = instanced_movers_[at.mover];
        if (!mover.shared_collision.read(mover.actor, true)) return false;
        const auto& box = live_instance(mover).box;
        lo = box.lo;
        hi = box.hi;
    }
    // A whole unit of room, more than the rounding of the box tests of a cast.
    const Vec3 room{1, 1, 1};
    float near;
    return slab_test(lo, hi, room, start, SlabDirection(sub(end, start)), 1.f, &near);
}

// Copy what the next scans compare into the mover's row. A level holds a few
// kinds of `rest` only. One that changes its scale all the time could make any
// number of them: past the limit a mover is checked through its own record.
void CollisionGeometry::capture_mover(const InstancedMover& mover) const {
    if (mover_rows_slow || !mover.blocks.ready) return;
    const auto& from = mover.blocks;
    const auto fits = [&](const MoverRest& rest) {
        return rest.owner_class == mover.owner_class && rest.component_class == mover.component_class &&
               rest.origin == from.origin && rest.scale == from.scale && rest.local == from.local &&
               rest.flags == from.flags && rest.mask == from.mask && rest.saved_flags == from.saved_flags &&
               !std::memcmp(rest.bytes.data(), from.bytes.data() + 24, rest.bytes.size());
    };
    const MoverRest* shared = mover.rest && fits(*mover.rest) ? mover.rest : nullptr;
    for (size_t i = 0; !shared && i < mover_rests_.size(); ++i)
        if (fits(*mover_rests_[i])) shared = mover_rests_[i].get();
    if (!shared) {
        constexpr size_t limit = 32;
        if (mover_rests_.size() == limit) return;
        auto rest = std::make_unique<MoverRest>(MoverRest{mover.owner_class, mover.component_class, from.origin,
            from.scale, from.local, from.flags, from.mask, from.saved_flags, {}});
        std::memcpy(rest->bytes.data(), from.bytes.data() + 24, rest->bytes.size());
        mover_rests_.push_back(std::move(rest));
        shared = mover_rests_.back().get();
    }
    mover.rest = shared;
    auto& row = mover_rows_[size_t(&mover - instanced_movers_.data())];
    std::memcpy(row.origin.data(), from.bytes.data(), row.origin.size());
    row.box = mover.placed.box;
    row.rest = shared;
}

const alc3::Instance& CollisionGeometry::live_instance(const InstancedMover& mover) const {
    const size_t slot = size_t(&mover - instanced_movers_.data());
    mover_batches_[slot] = 0;
    Object* owner = mover.component->outer;
    const auto offset = [](Object* object, const char* name, PropKind kind, int size) -> int32_t {
        const auto* field = find_prop(object, name);
        if (!field || field->pk != kind || field->size() < size) return -1;
        return field->offset;
    };
    // Bind only layout. Matinee, VM writes and native movement can all change
    // the pose between two queries in the same tick, so read the live bytes.
    Class* owner_class = owner ? owner->cls : nullptr;
    const bool rebind = mover.owner_class != owner_class || mover.component_class != mover.component->cls;
    if (mover.owner_class != owner_class) {
        mover.owner_class = owner_class;
        mover.location = offset(owner, "Location", PropKind::Struct, sizeof(Vec3));
        mover.rotation = offset(owner, "Rotation", PropKind::Struct, sizeof(Rot3));
        mover.draw_scale = offset(owner, "DrawScale", PropKind::Float, sizeof(float));
        mover.draw_scale3d = offset(owner, "DrawScale3D", PropKind::Struct, sizeof(Vec3));
        mover.pivot = offset(owner, "PrePivot", PropKind::Struct, sizeof(Vec3));
    }
    if (mover.component_class != mover.component->cls) {
        mover.component_class = mover.component->cls;
        mover.component_scale = offset(mover.component, "Scale3D", PropKind::Struct, sizeof(Vec3));
        if (mover.full_transform) {
            mover.translation = offset(mover.component, "Translation", PropKind::Struct, sizeof(Vec3));
            mover.component_rotation = offset(mover.component, "Rotation", PropKind::Struct, sizeof(Rot3));
            mover.uniform_scale = offset(mover.component, "Scale", PropKind::Float, sizeof(float));
            mover.absolute_translation.bind(find_prop(mover.component, "AbsoluteTranslation"));
            mover.absolute_rotation.bind(find_prop(mover.component, "AbsoluteRotation"));
            mover.absolute_scale.bind(find_prop(mover.component, "AbsoluteScale"));
        }
    }
    if (rebind && mover.full_transform)
        mover.blocks.bind(mover.location, mover.rotation, mover.draw_scale, mover.draw_scale3d, mover.pivot,
                          mover.translation, mover.component_rotation, mover.uniform_scale, mover.component_scale,
                          mover.absolute_translation.binding, mover.absolute_rotation.binding, mover.absolute_scale.binding);
    const auto* actor_data = owner ? owner->props : nullptr;
    const auto* local_data = mover.component->props;
    const bool fast = mover.unmoved();
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_CHECK_POSE") != nullptr;
    if (fast && !check) return mover.placed;
#else
    if (fast) return mover.placed;
#endif
    // Most movers are stationary. Compare the live fields in place before
    // constructing a 96-byte snapshot. Missing fields or property blocks
    // still go through the default-initialized snapshot below.
    const auto absolute_flags = [&]() -> uint32_t {
        return mover.absolute_translation.read(mover.component, false) |
               (mover.absolute_rotation.read(mover.component, false) << 1) |
               (mover.absolute_scale.read(mover.component, false) << 2);
    };
    if (mover.valid && owner && owner->props && mover.component->props) {
        const auto same = [](const uint8_t* props, int32_t field, const auto& value) {
            if (field < 0) return false;
            // Vita GCC calls memcmp for each 12-byte field. Fixed word
            // loads inline even when the property storage is unaligned.
            static_assert(sizeof value % sizeof(uint32_t) == 0);
            const auto* cached = reinterpret_cast<const uint8_t*>(&value);
            for (size_t i = 0; i < sizeof value; i += sizeof(uint32_t)) {
                uint32_t live, prior;
                std::memcpy(&live, props + field + i, sizeof live);
                std::memcpy(&prior, cached + i, sizeof prior);
                if (live != prior) return false;
            }
            return true;
        };
        const auto& old = mover.pose;
        const auto* a = owner->props;
        const auto* c = mover.component->props;
        const bool same_fields = same(a, mover.location, old.location) && same(a, mover.rotation, old.rotation) &&
            same(a, mover.draw_scale, old.draw_scale) && same(a, mover.draw_scale3d, old.draw_scale3d) &&
            same(c, mover.component_scale, old.component_scale) &&
            same(a, mover.pivot, old.pivot) &&
            (!mover.full_transform ||
             (same(c, mover.translation, old.translation) &&
              same(c, mover.component_rotation, old.component_rotation) &&
              same(c, mover.uniform_scale, old.uniform_scale) && absolute_flags() == old.absolute));
#if ME_HOST_CHECKS
        if (check && !pose_slow && mover.blocks.ready) {
            struct Audit {
                unsigned long long probes = 0, hits = 0, differences = 0;
                ~Audit() {
                    std::fprintf(stderr, "ME_CHECK_POSE probes=%llu hits=%llu differences=%llu\n",
                                 probes,hits,differences);
                }
            };
            static thread_local Audit audit;
            ++audit.probes;
            audit.hits += fast;
            if (fast != same_fields) {
                ++audit.differences;
                throw std::logic_error("mover block comparison changed pose equality");
            }
        }
#endif
        if (same_fields) {
            if (!pose_slow && !mover.blocks.ready) {
                mover.blocks.capture(a,c);
                capture_mover(mover);
            }
            return mover.placed;
        }
    }
    InstancedMover::Pose pose;
    const auto read = [](const uint8_t* props, int32_t field, auto& value) {
        if (field >= 0) std::memcpy(&value, props + field, sizeof value);
    };
    if (owner && owner->props) {
        read(owner->props, mover.location, pose.location);
        read(owner->props, mover.rotation, pose.rotation);
        read(owner->props, mover.draw_scale, pose.draw_scale);
        read(owner->props, mover.draw_scale3d, pose.draw_scale3d);
        read(owner->props, mover.pivot, pose.pivot);
    }
    if (mover.component->props) {
        read(mover.component->props, mover.component_scale, pose.component_scale);
        if (mover.full_transform) {
            read(mover.component->props, mover.translation, pose.translation);
            read(mover.component->props, mover.component_rotation, pose.component_rotation);
            read(mover.component->props, mover.uniform_scale, pose.uniform_scale);
            pose.absolute = absolute_flags();
        }
    }
    mover.blocks.ready = false;
    mover_rows_[slot].rest = nullptr;
    if (mover.valid && std::memcmp(&mover.pose, &pose, sizeof pose) == 0) {
        if (!pose_slow) {
            mover.blocks.capture(actor_data, local_data);
            capture_mover(mover);
        }
        return mover.placed;
    }

    // Neither comparison may reuse a placement while it is being rebuilt.
    mover.valid = false;
    mover.pose_id = 0x80000000u | ++mover_pose_;
    mover.visits = 0;
    auto& instance = mover.placed;
    instance = instanced_->instances[mover.index];
    InstanceTransform transform;
    if (mover.full_transform) {
        // Match the PC placement used by build_geometry, including its order
        // of operations. A scaled PrePivot can put a door's damage proxy
        // several storeys away if the live pose uses only the actor origin.
        float parent[3];
        collision_component_parent_transform(owner, mover.component, transform.m, parent);
        for (int k = 0; k < 3; ++k)
            for (int j = 0; j < 3; ++j) transform.m[k*4+j] *= parent[k];
        collision_compose_collection_transform(mover.component, transform.m, &instance.scale);
    } else {
        transform = actor_transform(pose.location, pose.rotation, pose.draw_scale, pose.draw_scale3d, pose.pivot);
        instance.scale = v3(transform.scale.x * pose.component_scale.x,
                            transform.scale.y * pose.component_scale.y,
                            transform.scale.z * pose.component_scale.z);
    }
    for (int axis = 0; axis < 4; ++axis)
        std::copy_n(transform.m + axis * 4, 3, instance.matrix + axis * 3);
    instance.box = instance.project(instanced_->parts[instance.mesh()].nodes[0].box);
    std::memcpy(&mover.pose, &pose, sizeof pose);
    mover.valid = true;
    if (!pose_slow) {
        mover.blocks.capture(actor_data, local_data);
        capture_mover(mover);
    }
    return instance;
}

const alc3::ProjectionCache::Face& alc3::ProjectionCache::project(
    const Instance& in, const Triangle& tri, const Vec3* positions, bool reverse) {
    auto& slot = faces[hash(in, &tri) >> 23];
    if (slot.instance != &in || slot.local != &tri || slot.reversed != reverse) {
        const Vec3 a = in.world(positions[tri.vertex[0]]);
        const Vec3 b = in.world(positions[tri.vertex[reverse ? 2 : 1]]);
        const Vec3 c = in.world(positions[tri.vertex[reverse ? 1 : 2]]);
        slot = {&in, &tri, a, b, c, normalize(cross(sub(b, a), sub(c, a))), reverse};
    }
    return slot;
}

struct CollisionGeometry::HullSpaces : std::unordered_map<const alc3::Instance*, PcHullSpace> {};
struct CollisionGeometry::FaceTrees {
    alc3::FaceTree kept[2];  // the last one first
    const alc3::FaceTree& of(const alc3::Part& part, uint32_t triangles) {
        if (kept[0].of == part.triangles) return kept[0];
        std::swap(kept[0], kept[1]);
        if (kept[0].of != part.triangles) kept[0].make(part, triangles);
        return kept[0];
    }
};

// Where the hulls of an instance stand, as the PC works it out from the numbers of its actor and component.
PcHullSpace CollisionGeometry::hull_space(const alc3::Instance& in, const Group& group) const {
    const bool fixed = &in >= instanced_->instances && &in < instanced_->instances + instanced_->instance_count;
    if (fixed && !hull_spaces_) hull_spaces_ = std::make_unique<HullSpaces>();
    if (fixed)
        if (const auto known = hull_spaces_->find(&in); known != hull_spaces_->end()) return known->second;
    const float* m = in.matrix;
    PcMatrix placed{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};
    Vec3 scale{1, 1, 1};
    if (!in.identity()) {
        scale = in.scale;
        placed = {{{m[0] * scale.x, m[1] * scale.x, m[2] * scale.x, 0}, {m[3] * scale.y, m[4] * scale.y, m[5] * scale.y, 0},
                   {m[6] * scale.z, m[7] * scale.z, m[8] * scale.z, 0}, {m[9], m[10], m[11], 1}}};
    }
    if (group.actor && group.component) {
        Vec3 own;
        const PcMatrix pc = pc_placement(group.actor, group.component, &own);
        // A thing that something else carries has another parent. Its placement is then the one that we keep.
        bool agrees = true;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 3; ++j) agrees = agrees && std::fabs(pc.m[i][j] - placed.m[i][j]) < (i < 3 ? 1e-4f + 1e-5f * std::fabs(placed.m[i][j]) : .05f);
        if (agrees) {
            placed = pc;
            scale = own;
        }
    }
    const PcHullSpace space(placed, scale);
    if (fixed) hull_spaces_->emplace(&in, space);
    return space;
}

bool CollisionGeometry::has_solids() const { return instanced_ && instanced_->solids; }

bool CollisionGeometry::require_solids(const std::string& level, std::string* error) const {
    if (has_solids()) return true;
    if (error) *error = "collision of level " + level + " has no solids (hulls and BSP tree): cook the chapter again";
    return false;
}

bool CollisionGeometry::near_tree(const Vec3& lo, const Vec3& hi) const {
    const auto& tree = instanced_->bsp_box;
    return instanced_->solids->leaves && lo.x <= tree.hi.x && tree.lo.x <= hi.x && lo.y <= tree.hi.y && tree.lo.y <= hi.y &&
           lo.z <= tree.hi.z && tree.lo.z <= hi.z;
}

static Vec3 lowest(const Vec3& a, const Vec3& b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
static Vec3 highest(const Vec3& a, const Vec3& b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }

CollisionHit CollisionGeometry::query_instanced(const Vec3& start, const Vec3& dir, const Vec3& extent,
                                                const Object* only, float min_z, bool cull, bool point,
                                                bool any, SweepContact contact,
                                                const Vec3* requested_delta, const LineTraceQuery* query,
                                                const uint32_t* candidates, size_t candidate_count,
                                                alc3::ProjectionCache* projections,
                                                uint32_t* blocking_instance, const ComponentTimes* times) const {
    const Vec3& motion = requested_delta ? *requested_delta : dir;
    const auto& view = *instanced_;
    if (candidates && !candidate_count && !view.tile_count && instanced_movers_.empty() && !view.solids) return {};
    CollisionHit hit;
    const auto part = query ? query->part : LineTraceQuery::Part::All;
    // `best` is the raw time after which nothing counts. `first` is what contacts are compared by: the same time, or for a
    // part of a line the time that the component of the PC reports. Many of those are 0, so the order decides more often.
    float best = 1.0f, first_time = 1.0f;
    uint32_t best_rank = UINT32_MAX;
    // Direct queries (including a ray hint) may arrive without a world trace.
    std::optional<ComponentTimes> local;
    if (!times && part != LineTraceQuery::Part::All)
        times = &local.emplace(dir, extent.x == 0.f && extent.y == 0.f && extent.z == 0.f);
    const auto closer_than_best = [&](float time, uint32_t rank, const Group& group) {
        if (!times) return time < best || (time == best && rank < best_rank);
        if (hit.hit && hit.component == group.component && hit.source == CollisionSource(group.source))
            return time < hit.time || (time == hit.time && rank < best_rank);
        const float t = times->of(time, CollisionSource(group.source));
        return t < first_time || (t == first_time && rank < best_rank);
    };
    const auto now_best = [&](float time, uint32_t rank, uint8_t source) {
        first_time = times ? times->of(time, CollisionSource(source)) : time;
        best = times ? std::min(1.f, first_time + times->most + 1e-6f) : time;
        best_rank = rank;
    };
    const bool ray = std::fabs(extent.x) + std::fabs(extent.y) + std::fabs(extent.z) < 1e-6f;
    const uint8_t block = ray ? 1 : 2;
    // Include the short, one-sided rays in TdPlayerPawn::CheckValidFloor.
    // Projectiles also use Clearance, with two-sided contacts.
    const bool pawn_sweep = !only && ((contact == SweepContact::Blocking && (!ray || cull)) ||
                                        (contact == SweepContact::Clearance && !ray && cull));
    const bool collect = query && query->hits;
    const bool filter_normal = cull || min_z > -2.0f;
    const SlabDirection slabs(dir);
    // A box meets a hull as a whole, like on the PC (box_hull_check), which grows its boxes by .1.
    bool by_hull = view.solids && !ray && (point || (!any && contact != SweepContact::Clearance && min_z <= -2.f));
#ifdef AMR_TEST_SWITCHES
    if (test_switch::exit_per_triangle) by_hull = false;  // that fault is one of the triangles
#endif
    // So does a line (ray_hull_check), and the tree of the level answers for its BSP.
    const bool by_ray = view.solids && ray && !point && !ray_triangles && min_z <= -2.f;
    const Vec3 grown = by_hull ? add(extent, {.1f, .1f, .1f}) : extent;
    auto intersects = [&](const alc3::Box& box) {
        if (contact != SweepContact::Any)
            return blocking_node(box.lo, box.hi, grown, start, slabs, best);
        if (point) return alc3::encloses({sub(box.lo, grown), add(box.hi, grown)}, {start, start});
        float near;
        // ALC1's strict rounded slab/best comparison can prune coincident
        // candidates. Keep boundary ties reachable, then compare kernel times
        // exactly. The guard affects traversal only.
        return slab_test(box.lo, box.hi, grown, start, slabs, 1.0f, &near) && (collect || near <= best + 4e-6f);
    };
    // The PC asks the tree of a level, not its faces. A query that wants floors only is ours, so it keeps the faces.
    const bool by_tree = view.solids && !only &&
                         (point || by_ray || (!any && !ray && min_z <= -2.f && contact != SweepContact::Clearance));
    const Group* tree = by_tree && view.bsp_group != alc3::kNoGroup ? &level_groups_[view.bsp_group] : nullptr;
    if (tree && point) {
        if (trace_group_enabled(*tree, block, only, query)) {
            Vec3 aside, normal;
            if (alc3::bsp_point(view, start, extent, &aside, &normal))
                return {true, 0.f, aside, normal, tree->actor, tree->component, CollisionSource::Bsp, -1};
        }
    } else if (tree && ray && part != LineTraceQuery::Part::Things && trace_group_enabled(*tree, block, only, query)) {
        const auto met = alc3::bsp_ray(view, start, add(start, motion));
        if (met.hit) {
            hit = {true, met.time, add(start, mul(dir, met.time)), met.normal, tree->actor, tree->component,
                   CollisionSource::Bsp, -1};
            int32_t face = -1;
            if (!any) hit.triangle = node_triangle(met.node, add(start, mul(dir, met.time)), &face);
            if (face >= 0 && query && query->bsp_material) {
                hit.materials = reinterpret_cast<const alc3::MeshMaterials*>(view.materials);
                hit.section = view.bsp_nodes[face].material;
            }
            if (any) return hit;
            if (collect) query->collect(hit);
            best = std::min(met.time, 1.f);
            best_rank = met.time < 1.f ? 0 : UINT32_MAX;
            if (part == LineTraceQuery::Part::All) first_time = best;
        }
    } else if (tree && part != LineTraceQuery::Part::Things && trace_group_enabled(*tree, block, only, query)) {
        const auto met = alc3::bsp_box(view, start, motion, extent, query && query->past_end);
        if (met.hit) {
            hit = {true, met.time, add(start, mul(dir, met.time)), met.normal, tree->actor, tree->component,
                   CollisionSource::Bsp, met.triangle};
            if (collect) query->collect(hit);
            best = std::min(met.time, 1.f);
            best_rank = met.time < 1.f ? 0 : UINT32_MAX;
        }
    }
    if (part == LineTraceQuery::Part::Bsp && by_tree) return hit;
    // The last hull of the current instance that a deep box was tested against.
    struct {
        const alc3::Instance* in = nullptr;
        uint32_t first = 0, end = 0;
        bool leaves = false;
    } solid;
    auto leaves_solid = [&](const alc3::Instance& in, uint8_t source, uint32_t ordinal) {
        if (solid.in != &in || ordinal < solid.first || ordinal >= solid.end) {
            const auto& mesh = view.meshes[in.mesh()];
            const auto& part = view.parts[in.mesh()];
            // Only reuse storage between searches. From find through leaves_hull
            // there are no filters or callbacks that could start a nested trace.
            // each_hull has a callback and keeps its own local hull.
            struct Scratch {
                SolidHull hull;
                std::vector<std::array<Vec3, 3>> faces;
            };
            thread_local Scratch scratch;
            auto& hull = scratch.hull;
            bool found = hull.find(part.triangles, mesh.triangles, source, ordinal);
#ifdef AMR_TEST_SWITCHES
            if (test_switch::exit_per_triangle && found) {
                hull.faces = {hull.faces[ordinal - hull.first]};
                hull.first = ordinal;
                hull.end = ordinal + 1;
            }
#endif
            solid = {&in, found ? hull.first : ordinal, found ? hull.end : ordinal + 1,
                     found && leaves_hull(hull, in, part.vertices, start, motion, extent, scratch.faces)};
        }
        return solid.leaves;
    };
    // `placed` is the instance of a triangle that belongs to a PC hull.
    auto triangle = [&](const Vec3& a, const Vec3& b, const Vec3& c, uint32_t rank,
                        uint32_t id, const Group& group, int32_t mesh_triangle = -1,
                        const alc3::Instance* placed = nullptr, const Vec3* projected_normal = nullptr) {
        Vec3 normal{};
        float time = 0.0f, depth = 0.0f;
        if (point) {
            if (!triangle_box_overlap(a, b, c, start, extent)) return false;
            if (any) { hit.hit = true; return true; }
        } else {
            if (projected_normal) normal = *projected_normal;
            else if (filter_normal || !ray) normal = normalize(cross(sub(b, a), sub(c, a)));
            if (normal.z < min_z || (cull && dot(normal, motion) >= 0.0f)) return false;
            if (ray) {
                if (!ray_triangle(start, dir, a, b, c, &time)) return false;
            } else {
                const Vec3 face = normal;
                const bool retail = query && query->retail_kdop && contact == SweepContact::Any &&
                                    CollisionSource(group.source) == CollisionSource::StaticMesh;
                const bool found = retail
                    ? retail_sweep_triangle(start, dir, extent, a, b, c, face, &time, &normal)
                    : sweep_triangle(start, dir, extent, a, b, c, face, 1.0f, contact, motion,
                                     &time, &normal, &depth, placed != nullptr);
                if (!found) return false;
                if (placed && contact != SweepContact::Any && (time <= best || collect) &&
                    dot(face, sub(start, a)) - std::fabs(face.x) * extent.x - std::fabs(face.y) * extent.y -
                        std::fabs(face.z) * extent.z < -2.f * kContactSkin &&
                    leaves_solid(*placed, group.source, uint32_t(mesh_triangle))) return false;
            }
            if (!(time >= 0.0f && time < 1.0f)) return false;
        }
        const uint32_t place = rank;
        // Most leaf triangles fail culling or clipping. Only fetch the
        // packed 24-bit traversal rank for an actual intersection.
        if (mesh_triangle >= 0) rank = alc3::rank_at(view.rank, rank);
        const bool closer = closer_than_best(time, rank, group);
        if (!closer && !collect) return false;
        if (point || (ray && !filter_normal)) normal = normalize(cross(sub(b, a), sub(c, a)));
        CollisionHit candidate{true, time, point ? start : add(start, mul(dir, time)), normal,
                               group.actor, group.component, CollisionSource(group.source), int32_t(id)};
        candidate.depth = depth;
        candidate.mesh_triangle = mesh_triangle;
        if (mesh_triangle >= 0) candidate.place = int32_t(place);
        if (collect) query->collect(candidate);
        if (closer) {
            now_best(time, rank, group.source);
            hit = candidate;
            if (any) return true;
        }
        return false;
    };
    // `pose` is the number of a mover's placement that is worth remembering.
    auto instance = [&](const alc3::Instance& in, bool moving, size_t slot = 0, uint32_t pose = 0) {
        solid.in = nullptr;  // movers share one storage
        uint32_t eligible = 0;
        for (unsigned source = 1; source < alc3::kSources; ++source) {
            if (in.groups[source] == alc3::kNoGroup) continue;
            const Group& group = level_groups_[in.groups[source]];
            if (trace_group_enabled(group, block, only, query))
                eligible |= 1u << source;
        }
        if (by_tree) eligible &= ~(1u << uint8_t(CollisionSource::Bsp));
        if (!eligible) return false;
        const auto& mesh = view.meshes[in.mesh()];
        const auto& part = view.parts[in.mesh()];
        const auto* positions = part.vertices;
        // Legacy PC ALC3 stores both the kDOP and BodySetup as blocking.
        // GOG UStaticMeshComponent::LineCheck (0xbb48d7) selects one.
        // 00BE3DDA defaults both UseSimpleLineCollision and UseSimpleBoxCollision
        // to true. 00DBAF6D selects by extent, including
        // detail meshes with no BodySetup, which miss at 0xdbafae.
        // This selection is independent of SweepContact. TdMove also
        // performs two-sided box traces, including zipline anticipation.
        // Marked cooks already encode the per-mesh policy.
        bool pc_body = false;
        bool reverse_pc_faces = false;
        bool marked = false;
        bool pc_mesh = false;  // of a package of the PC game
        const auto kdop = in.groups[uint8_t(CollisionSource::StaticMesh)];
        const auto convex = in.groups[uint8_t(CollisionSource::Convex)];
        const auto mesh_group = kdop != alc3::kNoGroup ? kdop : convex;
        const bool movement_trace = !only && query && (ray ? query->simple_line : query->simple_box);
        // Brush-only placements have no mesh policy. GOG UBrushComponent::LineCheck
        // (F0DC1B -> DD3EE5 -> DD2000) still crosses hull edges with the box axes.
        const auto brush = in.groups[uint8_t(CollisionSource::Brush)];
        bool pc_brush = false;
        const bool brush_ray = ray && !point && (eligible & (1u << uint8_t(CollisionSource::Brush)));
        if (brush_ray || (brush != alc3::kNoGroup && (by_hull || (pawn_sweep && !(query && query->complex))))) {
            const auto* component = level_groups_[brush].component;
            pc_brush = component && component->package && component->package->summary().is_me();
        }
        if (brush_ray && pc_brush && !(by_ray && view.mesh_hulls[in.mesh()].count) && alc3::encloses(in.box, {start, start})) {
            // A brush placement has no other source, so every triangle belongs to the volume.
            const auto corners = [&](size_t i, Vec3* out) {
                const auto& tri = part.triangles[i];
                for (int k = 0; k < 3; ++k) out[k] = in.world(positions[tri.vertex[k]]);
            };
            const Vec3 normal = facing_ray(dir);
            if (normal.z >= min_z && ray_starts_inside(start, dir, mesh.triangles, corners)) {
                const auto& group = level_groups_[brush];
                CollisionHit candidate{true, 0.f, start, normal, group.actor, group.component,
                                       CollisionSource::Brush, int32_t(in.first_id)};
                candidate.mesh_triangle = 0;
                if (collect) query->collect(candidate);
                const uint32_t rank = alc3::rank_at(view.rank, in.first_id);
                if (closer_than_best(0.f, rank, group)) {
                    now_best(0.f, rank, group.source);
                    hit = candidate;
                }
                return any;
            }
        }
        if ((pawn_sweep || movement_trace || by_hull || by_ray) && mesh_group != alc3::kNoGroup) {
            const auto& group = level_groups_[mesh_group];
            const auto* component = group.component;
            if (component && component->package && component->package->summary().is_me()) {
                // A marked cook has already left out the shape that this mesh does not use, and wound its hulls outward.
                pc_mesh = true;
                marked = group.blocks & Group::MeshPolicy;
                pc_body = !marked && !(query && query->complex) && !group.by_faces(ray && !point);
                if (pc_body) eligible &= ~(1u << uint8_t(CollisionSource::StaticMesh));
                else if (group.by_faces(ray && !point)) eligible &= 1u << uint8_t(CollisionSource::StaticMesh);
                if (!eligible) return false;
                // FaceTriData and the PC kDOP wind opposite to cross(b-a,c-a).
                // Reflected placements already reverse that winding. This
                // applies equally to roofs, ramps and narrow planks.
                if (cull && !in.identity()) {
                    const auto* m = in.matrix;
                    const float det = dot(v3(m[0], m[1], m[2]),
                                          cross(v3(m[3], m[4], m[5]), v3(m[6], m[7], m[8])));
                    reverse_pc_faces = det * in.scale.x * in.scale.y * in.scale.z > 0.f;
                }
            }
        }
        // A line meets both sides of a mesh triangle, and the normal is that of the triangle (0x00dafd80), also when it
        // points along the line. The PC winds them the other way round; 0x00dbb4d9 turns it for a reflected placement.
        if (by_ray) {
            const auto* m = in.matrix;
            reverse_pc_faces = in.identity() || dot(v3(m[0], m[1], m[2]), cross(v3(m[3], m[4], m[5]), v3(m[6], m[7], m[8]))) *
                                                    in.scale.x * in.scale.y * in.scale.z > 0.f;
        }
        if ((by_hull || by_ray) && (pc_body || pc_brush)) {
            const auto& set = view.mesh_hulls[in.mesh()];
            uint32_t listed = 0;
            for (uint32_t h = set.first; h < set.first + set.count; ++h) listed |= 1u << view.hulls[h].source;
            listed &= eligible;
            const auto group_of = [&](uint8_t source) -> const Group& { return level_groups_[in.groups[source]]; };
            const PcHullSpace space = listed ? hull_space(in, group_of(view.hulls[set.first].source)) : PcHullSpace();
            if (space.valid) {
                eligible &= ~listed;
                const Vec3 finish = add(start, motion), from = space.local(start), to = space.local(finish);
                const Vec3 reach{std::fabs(space.axes[0].x) * extent.x + std::fabs(space.axes[1].x) * extent.y + std::fabs(space.axes[2].x) * extent.z + .1f,
                                 std::fabs(space.axes[0].y) * extent.x + std::fabs(space.axes[1].y) * extent.y + std::fabs(space.axes[2].y) * extent.z + .1f,
                                 std::fabs(space.axes[0].z) * extent.x + std::fabs(space.axes[1].z) * extent.y + std::fabs(space.axes[2].z) * extent.z + .1f};
                Vec3 low = sub(lowest(from, to), reach), high = add(highest(from, to), reach);
                if (point) {  // 0x00dd5104..0x00dd51b1: the corners of the box, without the .1 of a move
                    low = high = space.local(sub(start, extent));
                    for (int i = 1; i < 8; ++i) {
                        const Vec3 corner = space.local({start.x + (i & 1 ? extent.x : -extent.x), start.y + (i & 2 ? extent.y : -extent.y),
                                                         start.z + (i & 4 ? extent.z : -extent.z)});
                        low = lowest(low, corner);
                        high = highest(high, corner);
                    }
                }
                HullAnswer first;  // its normal in the world
                Vec3 aside = start;
                const alc3::Hull* which = nullptr;
                // Hulls first when the box moves, box elements first when it stands still: 0x00dd3a30 and 0x00dd4be0.
                for (int pass = 0; pass < 2; ++pass) for (const auto* h = view.hulls + set.first; h != view.hulls + set.first + set.count; ++h) {
                    const bool element = h->source == uint8_t(CollisionSource::Box);
                    if (element != (pass == int(!point)) || !(listed & (1u << h->source))) continue;
                    // 0x00dd4071..0x00dd40d5
                    const Vec3 &lo = h->box.lo, &hi = h->box.hi;
                    if (element && !space.takes_elements()) continue;
                    if ((!element || !point) && (lo.x > high.x || low.x > hi.x || lo.y > high.y || low.y > hi.y || lo.z > high.z || low.z > hi.z)) continue;
                    const Vec3 *points = view.hull_vectors + h->vectors, *faces = points + h->points, *edges = faces + h->faces;
                    if (element) {
                        const BoxElement box = space.element(points, *faces);
                        if (point) {
                            float depth;
                            Vec3 n;
                            if (!box_element_point(box, start, extent, &depth, &n)) continue;
                            aside = add(start, mul(n, depth));
                            first.normal = n;
                            which = h;
                        } else {
                            const auto contact = ray ? ray_element_check(box, start, finish) : box_element_check(box, start, finish, extent);
                            if (contact.kind == HullAnswer::Miss || !(contact.time < first.time)) continue;
                            first = contact;
                            which = h;
                        }
                    } else {
                        const HullView hull{points, h->points, faces, h->faces, edges, h->edges};
                        if (point) {
                            float depth;
                            Vec3 n;
                            if (!box_hull_point(hull, space.axes, from, extent, &depth, &n)) continue;
                            aside = space.world({n.x * depth + from.x, n.y * depth + from.y, n.z * depth + from.z});
                            first.normal = space.world_normal(n);
                            which = h;
                        } else {
                            const auto contact = ray ? ray_hull_check(hull, from, to) : box_hull_check(hull, space.axes, from, to, extent);
                            if (contact.kind == HullAnswer::Miss || !(contact.time < first.time)) continue;
                            first = contact;
                            first.normal = space.world_normal(contact.normal);
                            which = h;
                        }
                    }
                    // A ray starting inside has the earliest possible time.
                    // Another hull of this instance cannot replace it on a tie.
                    if (!point && ((query && query->first_found) || (!any && ray && first.time == 0.f))) {
                        pass = 2;
                        break;
                    }
                    if (any) {
                        const auto& group = group_of(h->source);
                        hit = {true, point ? 0.f : first.time, start, first.normal, group.actor, group.component, CollisionSource(h->source), -1};
                        return true;
                    }
                }
                if (which) {
                    const auto facing = [&](uint32_t i) {
                        const auto* v = part.triangles[i].vertex;
                        const Vec3 a = in.world(positions[v[0]]), b = in.world(positions[v[1]]), c = in.world(positions[v[2]]);
                        return std::fabs(dot(normalize(cross(sub(b, a), sub(c, a))), first.normal));
                    };
                    const auto& group = group_of(which->source);
                    const uint16_t* triangles = view.hull_triangles + which->triangle;
                    const uint32_t side = hull_contact_side(triangles, which->triangles, facing);
                    const auto ordinal = part.triangles[side].ordinal;
                    const uint32_t rank = alc3::rank_at(view.rank, in.first_id + side);
                    CollisionHit contact{true, point ? 0.f : first.time, point ? aside : add(start, mul(dir, first.time)), first.normal,
                                         group.actor, group.component, CollisionSource(which->source), int32_t(in.first_id + ordinal)};
                    contact.mesh_triangle = int32_t(ordinal);
                    contact.start_penetrating = !ray && first.kind == HullAnswer::Inside;
                    if (point) {
                        hit = contact;
                        return true;
                    }
                    if (collect) query->collect(contact);
                    if (closer_than_best(first.time, rank, group)) {
                        now_best(first.time, rank, which->source);
                        hit = contact;
                    }
                }
                if (!eligible) return false;
            }
        }
        // A box that meets the triangles of a mesh: 0x00dbab60, 0x00dba660 and box_triangle_check.
        constexpr uint32_t kFaces = 1u << uint8_t(CollisionSource::StaticMesh);
        if (by_hull && !point && (eligible & kFaces) && pc_mesh && !box_faces_old) {
            const auto& group = level_groups_[in.groups[uint8_t(CollisionSource::StaticMesh)]];
            const PcHullSpace space = hull_space(in, group);
            if (space.valid) {
                eligible &= ~kFaces;
                const Vec3 from = space.local_to_faces(start), to = space.local_to_faces(add(start, motion));
                const auto when = [](const HullAnswer& a) { return a.kind == HullAnswer::Inside ? -1.f : a.time; };
                HullAnswer first;
                uint32_t which = UINT32_MAX;
                bool by_order = false, even = false;  // the answer hangs on the order in which the PC meets its leaves
                visit_alc3(part.nodes, [&](const alc3::Box& box) { return in.project(box); }, intersects, [&](uint32_t begin, uint32_t count) {
                    for (uint32_t i = begin; i < begin + count; ++i) {
                        const auto& tri = part.triangles[i];
                        if (tri.source != uint8_t(CollisionSource::StaticMesh)) continue;
                        const Vec3 corner[3] = {positions[tri.vertex[0]], positions[tri.vertex[1]], positions[tri.vertex[2]]};
                        const auto met = box_triangle_check(corner, space.axes, from, to, extent);
                        if (met.kind == HullAnswer::Miss) continue;
                        by_order |= met.kind == HullAnswer::Close || (when(met) <= 0.f && when(first) <= 0.f);
                        if (which != UINT32_MAX && when(met) == when(first))
                            even |= tri.section != part.triangles[which].section || dot(met.normal, first.normal) < .9999f;
                        else if (when(met) < when(first)) even = false;
                        if (which != UINT32_MAX && (when(met) > when(first) ||
                            (when(met) == when(first) && part.triangles[which].ordinal < tri.ordinal))) continue;
                        first = met;
                        which = i;
                    }
                    return false;
                });
                if (by_order || even) {
                    if (!face_trees_) face_trees_ = std::make_unique<FaceTrees>();
                    const auto& tree = face_trees_->of(part, mesh.triangles);
                    if (!tree.nodes.empty()) tree.walk(part, {space.axes, from, to, extent, space.reach(extent)}, &first, &which);
                }
                if (which != UINT32_MAX) {
                    const auto ordinal = part.triangles[which].ordinal;
                    const uint32_t rank = alc3::rank_at(view.rank, in.first_id + which);
                    CollisionHit contact{true, first.time, add(start, mul(dir, first.time)), space.world_normal(first.normal),
                                         group.actor, group.component, CollisionSource::StaticMesh, int32_t(in.first_id + ordinal)};
                    contact.mesh_triangle = int32_t(ordinal);
                    contact.place = int32_t(in.first_id + which);
                    contact.start_penetrating = first.kind == HullAnswer::Inside;
                    if (any) {
                        hit = contact;
                        return true;
                    }
                    if (collect) query->collect(contact);
                    if (closer_than_best(first.time, rank, group)) {
                        now_best(first.time, rank, uint8_t(CollisionSource::StaticMesh));
                        hit = contact;
                    }
                }
                if (!eligible) return false;
            }
        }
        // A live mover reuses storage for different poses. Its bounds
        // were already checked, and none of its projections may persist.
        auto* clip = !moving && projections ? projections->clip : nullptr;
        const alc3::WindowClip::Slot* range = nullptr;
        if (clip) {
            auto& entry = clip->slots[projections->first_instance + slot];
            if (entry.state == alc3::WindowClip::State::Pending) clip->build(entry, view, in);
            if (entry.state == alc3::WindowClip::State::Clipped) range = &entry;
        }
        auto* cache = !moving && (range || !in.identity()) ? projections : nullptr;
        auto triangles = [&](uint32_t first, uint32_t count, uint32_t mask = 255) {
            for (uint32_t i = first; i < first + count; ++i) {
                if (!(mask & (1u << (i-first)))) continue;
                const auto& tri = part.triangles[i];
                if (!(eligible & (1u << tri.source))) continue;
                const auto source = CollisionSource(tri.source);
                const bool reverse = reverse_pc_faces &&
                    (source == CollisionSource::StaticMesh || (source == CollisionSource::Convex && !marked));
                const uint32_t rank = in.first_id + i;
                const auto& group = level_groups_[in.groups[tri.source]];
                const bool box_axes = ((pc_body || marked) && source == CollisionSource::Convex) ||
                                      (pc_brush && source == CollisionSource::Brush);
                if (cache) {
                    const auto& t = cache->project(in, tri, positions, reverse);
                    if (triangle(t.a, t.b, t.c, rank, in.first_id + tri.ordinal, group,
                                 int32_t(tri.ordinal), box_axes ? &in : nullptr, &t.normal)) return true;
                } else {
                    const Vec3 a = in.world(positions[tri.vertex[0]]);
                    const Vec3 b = in.world(positions[tri.vertex[reverse ? 2 : 1]]);
                    const Vec3 c = in.world(positions[tri.vertex[reverse ? 1 : 2]]);
                    if (triangle(a, b, c, rank, in.first_id + tri.ordinal, group,
                                 int32_t(tri.ordinal), box_axes ? &in : nullptr)) return true;
                }
            }
            return false;
        };
        if (range) {
            for (size_t j = range->first; j < range->first + range->count; ++j) {
                const auto& leaf = clip->leaves[j];
                if (intersects(leaf.node.box) &&
                    triangles(leaf.node.index(), leaf.node.count(), leaf.mask)) return true;
            }
            return false;
        }
        alc3::SweepMemo::Entry* memo = nullptr;
        // Only the short-sweep window supplies projections, and trace_level
        // passes the requested motion as dir. A mover takes part under the
        // number of its placement, which no later placement gets.
        // Multi-hit collectors always visit the mesh.
        if (projections && (!moving || pose) && !collect && !point) {
            if (!sweep_cache_) sweep_cache_ = std::make_unique<SweepCache>();
            const uint32_t index = pose ? pose : uint32_t(&in - view.instances);
            const uint32_t mode = (uint32_t(times != nullptr) << 7) | (uint32_t(pc_brush) << 6) | (uint32_t(contact) << 4) | (uint32_t(cull) << 3) |
                (uint32_t(reverse_pc_faces) << 2) | (uint32_t(pc_body) << 1) |
                uint32_t(query && query->retail_kdop);
            const auto level = projections->level;
            const alc3::SweepMemo::Key key{start, dir, extent, min_z, first_time, best_rank, index, eligible, mode, level};
            const uint32_t hash = vertex_hash(float_bits(start.x), float_bits(start.y), float_bits(start.z)) ^
                                  (index * 0x9e3779b1u) ^ vertex_hash(float_bits(dir.x), float_bits(dir.y), float_bits(dir.z));
            if (me_path_slow) {
                if (!sweep_cache_->original)
                    sweep_cache_->original = std::make_unique<alc3::SweepMemo::Entry[]>(64);
                memo = &sweep_cache_->original[hash >> 26];
            } else {
                if (!projections->sweeps) projections->sweeps = std::make_unique<alc3::SweepMemo>();
                memo = &projections->sweeps->slots[(hash ^ (level * 0x85ebca6bu)) >> 23];
            }
            // eligible is nonzero, so a zero-initialized key cannot match.
            if (std::memcmp(&memo->key, &key, sizeof key) == 0) {
                if (memo->rank != UINT32_MAX) {
                    const auto& group = level_groups_[in.groups[uint8_t(memo->source)]];
                    now_best(memo->time, memo->rank, uint8_t(memo->source));
                    hit = {true, memo->time, add(start, mul(dir, memo->time)), memo->normal,
                           group.actor, group.component, memo->source, memo->triangle};
                    hit.depth = memo->depth;
                    hit.mesh_triangle = memo->ordinal;
                }
                return false;
            }
            memo->key = key;
            memo->rank = UINT32_MAX;
        }
        // Validation requires project(root) to enclose the tested instance
        // box. Movers use project(root) itself under the captured pose.
        const auto* nodes = part.nodes;
        const auto project = [&](const alc3::Box& box) {
            return cache ? cache->project(in, box) : in.project(box);
        };
        const auto* leaves = memo && mesh.nodes >= 15
            ? sweep_cache_->candidates(memo->key.instance, nodes, project, start, dir, extent)
            : nullptr;
        bool stop = false;
        if (leaves && leaves->count <= std::size(leaves->nodes)) {
            // The loader checks child containment, and projection and slab
            // tests are monotone in each endpoint. An intersecting leaf
            // therefore passes every ancestor with the same or earlier best.
            for (unsigned i = 0; i < leaves->count; ++i) {
                const auto& leaf = leaves->nodes[i];
                if (intersects(leaf.box) && triangles(leaf.index(), leaf.count())) return true;
            }
        } else {
            stop = visit_alc3<true>(nodes, project, intersects, triangles);
        }
        if (memo && (first_time != memo->key.best || best_rank != memo->key.best_rank)) {
            memo->rank = best_rank;
            memo->time = hit.time;
            memo->depth = hit.depth;
            memo->normal = hit.normal;
            memo->triangle = hit.triangle;
            memo->ordinal = hit.mesh_triangle;
            memo->source = hit.source;
        }
        return stop;
    };
    // Reject static misses before entering the mesh and hull visitor. Movers
    // have already passed the same test on their live bounds below.
    const auto static_instance = [&](uint32_t index, size_t slot) {
        const auto& in = view.instances[index];
        return intersects(in.box) && instance(in, false, slot);
    };
    if (candidates) {
        for (size_t i = 0; i < candidate_count; ++i)
            if (static_instance(candidates[i], i)) return hit;
        if (any) return hit;  // A hint probes just one static instance.
    } else if (view.instance_count && visit_alc3(view.tlas, [](const alc3::Box& box) { return box; }, intersects,
            [&](uint32_t first, uint32_t count) {
                for (uint32_t i = first; i < first + count; ++i) {
                    const uint32_t index = view.order[i];
                    if ((instanced_mover_mask_.empty() || !instanced_mover_mask_[index]) &&
                        static_instance(index, 0)) {
                        if (blocking_instance) *blocking_instance = index;
                        return true;
                    }
                }
                return false;
            })) return hit;
    // A moving door can leave its cooked top-level bounds entirely. Query
    // its local mesh under a fresh broad-phase box and keep its cooked ranks.
    const uint64_t batch = query ? query->sweep_batch : 0;
    if (!instanced_movers_.empty()) {
        // Keep only an ordered subsequence. Never use the closest hit so far
        // to build this list. The next cast may travel in another direction.
        auto& window = mover_window_;
        // A yes/no cast that stops early leaves the window unbuilt.
        const bool cache = batch && query->nearby_movers && !only && !window.busy;
        // A cast that leaves the window looks at every mover anyway, so it
        // draws the window anew around itself.
        const bool same_batch = cache && window.batch == batch;
        bool build = cache && !same_batch;
        bool reuse = false;
        if (cache) {
            const auto end = add(start, dir);
            const auto bounds = alc3::unite({start, start}, {end, end});
            // Leave room for the different rounded slab expressions at
            // the boundary. An escaping cast simply uses the complete list.
            const auto padded = add(extent, {1, 1, 1});
            const alc3::Box sweep{sub(bounds.lo, padded), add(bounds.hi, padded)};
            if (same_batch) {
                reuse = alc3::encloses({window.lo, window.hi}, sweep);
                build = !reuse && !probe_batch_slow;
            }
            if (build) {
                window.batch = 0;
                window.movers.clear();
                window.lo = sub(sweep.lo, {128, 128, 192});
                window.hi = add(sweep.hi, {128, 128, 192});
            }
        }
        // A nested query from a filter may read movers but cannot overwrite
        // the outer query's list, even if it supplies its own batch.
        struct Guard {
            bool& busy;
            bool old;
            ~Guard() { busy = old; }
        } guard{window.busy, window.busy};
        window.busy = true;
#if ME_HOST_CHECKS
        static const bool check = std::getenv("ME_CHECK_MOVERS") != nullptr;
        if (check && same_batch) {
            struct Audit {
                unsigned long long poses = 0, casts = 0, misses = 0;
                ~Audit() {
                    std::fprintf(stderr, "ME_CHECK_MOVERS casts=%llu poses=%llu differences=%llu\n",
                                 casts, poses, misses);
                }
            };
            static Audit audit;
            ++audit.casts;
            size_t next = 0;
            for (size_t i = 0; i < instanced_movers_.size(); ++i) {
                const auto& mover = instanced_movers_[i];
                const bool listed = next < window.movers.size() && window.movers[next].index == i;
                if (listed) ++next;
                if (!mover.shared_collision.read(mover.actor, true)) continue;
                ++audit.poses;
                const auto saved = mover.pose;
                const auto& live = live_instance(mover);
                mover_batches_[i] = batch;
                if (std::memcmp(&saved, &mover.pose, sizeof saved) ||
                    (reuse && !listed && intersects(live.box))) {
                    ++audit.misses;
                    throw std::logic_error("walking mover changed or missing: " + mover.actor->path());
                }
            }
        }
#endif
        // Most movers are nowhere near. A box that stays a whole unit clear of
        // the swept volume fails every rounded slab test of intersects(). Beyond
        // these coordinates a float no longer guarantees that unit.
        const auto in_range = [](const Vec3& v) {
            constexpr float limit = 1048576.f;
            return std::fabs(v.x) <= limit && std::fabs(v.y) <= limit && std::fabs(v.z) <= limit;
        };
        const bool bounded = !pose_slow && in_range(start) && in_range(dir) && in_range(extent);
        const Vec3 tip = add(start, dir), room = add(extent, {1, 1, 1});
        const Vec3 lo = sub({std::min(start.x, tip.x), std::min(start.y, tip.y), std::min(start.z, tip.z)}, room);
        const Vec3 hi = add({std::max(start.x, tip.x), std::max(start.y, tip.y), std::max(start.z, tip.z)}, room);
        const auto far_away = [&](const alc3::Box& b) {
            return bounded && ((b.hi.x < lo.x) | (b.lo.x > hi.x) | (b.hi.y < lo.y) | (b.lo.y > hi.y) |
                               (b.hi.z < lo.z) | (b.lo.z > hi.z));
        };
#if ME_HOST_CHECKS
        static const bool check_pose = std::getenv("ME_CHECK_POSE") != nullptr;
#else
        constexpr bool check_pose = false;
#endif
        const MoverRow* const rows = mover_rows_slow ? nullptr : mover_rows_.data();
        const auto in_window = [&](const alc3::Box& box) {
            return !(box.hi.x < window.lo.x || box.lo.x > window.hi.x ||
                     box.hi.y < window.lo.y || box.lo.y > window.hi.y ||
                     box.hi.z < window.lo.z || box.lo.z > window.hi.z);
        };
        const auto mover_in_way = [&](const InstancedMover& mover) {
            const auto placed = mover.placed;
            // Filling a leaf set costs a few sweeps. A mover on its way has a
            // new placement each tick and would never earn that back.
            constexpr uint32_t settled = 8;
            const uint32_t pose = !mover_tree_slow && mover.visits++ >= settled ? mover.pose_id : 0;
            return instance(placed, true, 0, pose);
        };
        // Without a store into a mover since the last query, its list still holds.
        bool listed = mover_mark && mover_marks_ && rows && !only && !check_pose;
        if (listed && !reuse && mover_list_.mark != mover_mark) {
            if (guard.old) listed = false;
            else read_movers();
        }
        if (listed) {
#if ME_HOST_CHECKS
            static const bool check_mark = std::getenv("ME_CHECK_MOVER_MARK") != nullptr;
            if (check_mark && !reuse) check_mover_list();
#endif
            for (const NearMover& near : reuse ? window.movers : mover_list_.movers) {
                if (build) {
                    if (!in_window(near.box)) continue;
                    window.movers.push_back(near);
                }
                if (far_away(near.box) || !intersects(near.box)) continue;
                if (mover_in_way(instanced_movers_[near.index])) return hit;
            }
        }
        const size_t count = listed ? 0 : reuse ? window.movers.size() : instanced_movers_.size();
        for (size_t n = 0; n < count; ++n) {
            const size_t i = reuse ? window.movers[n].index : n;
            const auto& mover = instanced_movers_[i];
            const MoverRow* row = rows ? rows + i : nullptr;
            if (only ? only != (row ? row->component : mover.component)
                     : !(row ? row->shared_collision.read(row->actor, true)
                             : mover.shared_collision.read(mover.actor, true))) continue;
            if (!batch || batch != mover_batches_[i]) {
                if (check_pose) {
                    // The row must never call a mover unmoved that the field
                    // reads place anew, and it must hold the live box.
                    const auto& packed = mover_rows_[i];
                    const bool same = packed.unmoved();
                    const uint32_t before = mover.pose_id;
                    live_instance(mover);
                    if (same && (before != mover.pose_id ||
                                 std::memcmp(&packed.box, &mover.placed.box, sizeof packed.box)))
                        throw std::logic_error("mover row changed pose equality");
                } else if (!(row ? row->unmoved() : mover.unmoved())) {
                    live_instance(mover);
                }
                if (batch) mover_batches_[i] = batch;
            }
            const auto& box = row && row->rest ? row->box : mover.placed.box;
            if (build) {
                if (!in_window(box)) continue;
                window.movers.push_back({box, uint32_t(i)});
            }
            if (far_away(box)) {
                if (check_pose && intersects(box)) throw std::logic_error("skipped a mover in the way");
                continue;
            }
            if (!intersects(box)) continue;
            if (mover_in_way(mover)) return hit;
        }
        if (build) window.batch = batch;
    }

    for (uint32_t i = 0; i < view.tile_count; ++i) {
        const auto& tile = view.tiles[i];
        if (!intersects(tile.box)) continue;
        const Group& group = level_groups_[tile.group];
        if (!trace_group_enabled(group, block, only, query)) continue;
        const auto* samples = view.terrain_data + tile.offset;
        uint32_t id = tile.first_id;
        for (uint32_t cell = 0; cell < tile.cells(); ++cell) {
            const uint8_t flags = tile.flags(samples, cell);
            if (flags & alc3::kHole) continue;
            Vec3 quad[4];
            tile.corners(samples, cell, quad);
            alc3::Box box{quad[0],quad[0]};
            for (int j = 1; j < 4; ++j) box = alc3::unite(box, {quad[j],quad[j]});
            if (intersects(box)) {
                for (const auto& tris : alc3::kTerrainCorners[bool(flags & alc3::kFlip)]) {
                    if (triangle(quad[tris[0]], quad[tris[1]], quad[tris[2]], id, id, group)) return hit;
                    ++id;
                }
            } else {
                id += 2;
            }
        }
    }
    return hit;
}

bool CollisionGeometry::instanced_triangle(size_t index, Vec3 out[3], uint32_t* group) const {
    const auto& view = *instanced_;
    if (index >= view.mesh_triangles) {
        if (!view.tile_count) return false;
        const auto* tile = std::upper_bound(view.tiles, view.tiles + view.tile_count, index,
            [](size_t id, const alc3::TerrainTile& t) { return id < t.first_id; }) - 1;
        const auto* samples = view.terrain_data + tile->offset;
        size_t ordinal = index - tile->first_id;
        for (uint32_t cell = 0; cell < tile->cells(); ++cell) {
            const uint8_t flags = tile->flags(samples, cell);
            if (flags & alc3::kHole) continue;
            if (ordinal >= 2) { ordinal -= 2; continue; }
            Vec3 quad[4];
            tile->corners(samples, cell, quad);
            const auto& tris = alc3::kTerrainCorners[bool(flags & alc3::kFlip)][ordinal];
            for (int corner = 0; corner < 3; ++corner) out[corner] = quad[tris[corner]];
            if (group) *group = tile->group;
            return true;
        }
        return false;
    }
    const auto* cooked = std::upper_bound(view.instances, view.instances + view.instance_count, index,
        [](size_t id, const alc3::Instance& inst) { return id < inst.first_id; }) - 1;
    const auto* mover = instanced_mover(uint32_t(cooked - view.instances));
    const auto instance = mover ? live_instance(*mover) : *cooked;
    const auto* in = &instance;
    const auto& mesh = view.meshes[in->mesh()];
    const auto& part = view.parts[in->mesh()];
    // The diagnostic lookup is cold. Retain the original ID without a second
    // per-triangle reverse lookup table in the resident image.
    for (uint32_t i = 0; i < mesh.triangles; ++i) {
        const auto& tri = part.triangles[i];
        if (tri.ordinal != index - in->first_id) continue;
        for (int c = 0; c < 3; ++c) out[c] = in->world(part.vertices[tri.vertex[c]]);
        if (group) *group = in->groups[tri.source];
        return true;
    }
    return false;
}

bool CollisionGeometry::trace_node(uint32_t node_index, const Vec3& start, const Vec3& dir, const SlabDirection& slabs,
                                   const Vec3& extent, float max_time, float* best,
                                   CollisionHit* hit, const Object* only_component,
                                   float min_normal_z, bool cull_backfaces,
                                   SweepContact contact, const Vec3* requested_delta, const LineTraceQuery* query) const {
    const Vec3& motion = requested_delta ? *requested_delta : dir;
    const BvhNode& node = node_data()[node_index];
    const bool collect = query && query->hits;
    if (contact != SweepContact::Any) {
        if (!blocking_node(node.bmin, node.bmax, extent, start, slabs, *best)) return false;
    } else {
        float near;
        if (!slab_test(node.bmin, node.bmax, extent,
                       start, slabs, max_time, &near) || (!collect && near > *best)) return false;
    }
    if (node.count) {
        bool found = false;
        const bool ray = extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
        // The normal is only needed for the filters or for a hit's result; a
        // plain ray miss does not compute it.
        const bool filter_normal = cull_backfaces || min_normal_z > -2.0f;
        for (uint32_t i = 0; i < node.count; ++i) {
            const Triangle& t = triangle_data()[order_data()[node.start + i]];
            const Group& g = group_data()[t.group];
            if (!trace_group_enabled(g, ray ? 1 : 2, only_component, query)) continue;
            if (!only_component && query && (ray ? query->simple_line : query->simple_box) && !query->complex &&
                g.unused_shape(ray)) continue;
            Vec3 normal{0, 0, 0};
            if (filter_normal || !ray) normal = triangle_normal(t);
            if (normal.z < min_normal_z) continue;
            if (cull_backfaces && dot(normal, motion) >= 0.0f) continue;
            const Vec3 a = vertex_data()[t.v[0]], b = vertex_data()[t.v[1]], c = vertex_data()[t.v[2]];
            float tt = 0.0f, depth = 0.0f;
            Vec3 nrm = normal;
            if (ray) {
                if (!ray_triangle(start, dir, a, b, c, &tt)) continue;
                if (!filter_normal) nrm = triangle_normal(t);
            } else {
                const bool retail = query && query->retail_kdop && contact == SweepContact::Any &&
                                    CollisionSource(g.source) == CollisionSource::StaticMesh;
                const bool found = retail
                    ? retail_sweep_triangle(start, dir, extent, a, b, c, normal, &tt, &nrm)
                    : sweep_triangle(start, dir, extent, a, b, c, normal, max_time, contact, motion,
                                     &tt, &nrm, &depth);
                if (!found) continue;
            }
            if (tt < 0.0f || tt >= max_time || (!collect && tt >= *best)) continue;
            CollisionHit candidate{true, tt, add(start, mul(dir, tt)), nrm, g.actor, g.component,
                                   CollisionSource(g.source), int32_t(order_data()[node.start + i])};
            candidate.depth = depth;
            if (query && query->material && candidate.source == CollisionSource::StaticMesh) {
                size_t first = size_t(candidate.triangle);
                while (first && triangle_data()[first - 1].group == t.group) --first;
                candidate.mesh_triangle = candidate.triangle - int32_t(first);
            }
            if (collect) query->collect(candidate);
            if (tt < *best) {
                *best = tt;
                *hit = candidate;
                found = true;
            }
        }
        return found;
    }
    // Depth-first layout: the left child is the next node.
    const bool a = trace_node(node_index + 1, start, dir, slabs, extent, max_time, best, hit,
                              only_component, min_normal_z, cull_backfaces, contact, requested_delta, query);
    const bool b = trace_node(node.start, start, dir, slabs, extent, max_time, best, hit, only_component,
                              min_normal_z, cull_backfaces, contact, requested_delta, query);
    return a || b;
}

bool CollisionGeometry::point_node(uint32_t node_index, const Vec3& center, const Vec3& extent,
                                   CollisionHit* out, bool complex, const CollisionActorFilter* filter) const {
    const BvhNode& node = node_data()[node_index];
    if (node.bmin.x - extent.x > center.x || node.bmax.x + extent.x < center.x ||
        node.bmin.y - extent.y > center.y || node.bmax.y + extent.y < center.y ||
        node.bmin.z - extent.z > center.z || node.bmax.z + extent.z < center.z)
        return false;
    if (node.count) {
        const bool ray = extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
        for (uint32_t i = 0; i < node.count; ++i) {
            const Triangle& t = triangle_data()[order_data()[node.start + i]];
            const Group& g = group_data()[t.group];
            if (!group_enabled(g, ray)) continue;
            if (!g.admits(ray, complex) || (filter && !(*filter)(g.actor))) continue;
            if (!complex && g.unused_shape(ray)) continue;
            const Vec3 a = vertex_data()[t.v[0]], b = vertex_data()[t.v[1]], c = vertex_data()[t.v[2]];
            if (!triangle_box_overlap(a, b, c, center, extent)) continue;
            if (out) {
                out->hit = true;
                out->time = 0.0f;
                out->location = center;
                out->normal = triangle_normal(t);
                out->actor = g.actor;
                out->component = g.component;
                out->source = CollisionSource(g.source);
                out->triangle = int32_t(order_data()[node.start + i]);
            }
            return true;
        }
        return false;
    }
    return point_node(node_index + 1, center, extent, out, complex, filter) ||
           point_node(node.start, center, extent, out, complex, filter);
}

void CollisionGeometry::each_hull(const Vec3& lo, const Vec3& hi, const LineTraceQuery* query,
                                  const std::function<void(const WorldHull&)>& visit) const {
    if (!instanced_) return;
    const auto& view = *instanced_;
    const auto meets = [&](const alc3::Box& b) {
        return b.lo.x < hi.x && b.hi.x > lo.x && b.lo.y < hi.y && b.hi.y > lo.y && b.lo.z < hi.z && b.hi.z > lo.z;
    };
    const auto instance = [&](const alc3::Instance& in) {
        if (!meets(in.box)) return;
        const auto& mesh = view.meshes[in.mesh()];
        const auto& part = view.parts[in.mesh()];
        for (const auto source : {CollisionSource::Convex, CollisionSource::Brush}) {
            const auto id = in.groups[uint8_t(source)];
            if (id == alc3::kNoGroup) continue;
            const auto& group = level_groups_[id];
            if (!trace_group_enabled(group, 2, nullptr, query)) continue;
            WorldHull out{group.actor, group.component, {}};
            // find() leaves the next hull in place when a triangle of something else lies before it.
            for (SolidHull hull;; ) {
                const uint32_t at = hull.end;
                hull.end = 0;
                hull.find(part.triangles, mesh.triangles, uint8_t(source), at);
                if (hull.end <= at) break;
                out.triangles.clear();
                for (const auto& f : hull.faces) {
                    const auto corner = [&](int k) { return in.world(part.vertices[f[k]]); };
                    out.triangles.push_back({corner(0), corner(1), corner(2)});
                }
                visit(out);
            }
        }
    };
    if (view.instance_count)
        visit_alc3(view.tlas, [](const alc3::Box& box) { return box; }, meets, [&](uint32_t first, uint32_t count) {
            for (uint32_t i = first; i < first + count; ++i)
                if (instanced_mover_mask_.empty() || !instanced_mover_mask_[view.order[i]]) instance(view.instances[view.order[i]]);
            return false;
        });
    for (const auto& mover : instanced_movers_)
        if (mover.valid && mover.shared_collision.read(mover.actor, true)) instance(mover.placed);
}

bool CollisionGeometry::mesh_faces(const Object* component, const Vec3& lo, const Vec3& hi, const FaceVisit& visit) const {
    if (!component) return false;
    const auto meets = [&](const alc3::Box& b) {
        return b.lo.x <= hi.x && b.hi.x >= lo.x && b.lo.y <= hi.y && b.hi.y >= lo.y && b.lo.z <= hi.z && b.hi.z >= lo.z;
    };
    const auto show = [&](const Vec3& a, const Vec3& b, const Vec3& c, bool inward) {
        const Vec3 corner[3] = {a, b, c};
        if (!meets({lowest(lowest(a, b), c), highest(highest(a, b), c)})) return;
        const Vec3 normal = normalize(cross(sub(b, a), sub(c, a)));
        visit(corner, inward ? mul(normal, -1.f) : normal);
    };
    // The meshes of the PC wind their triangles the other way round, see query_instanced.
    const bool pc = component->package && component->package->summary().is_me();
    for (const auto& other : replacement_meshes_)
        if (other.first == component) return other.second->mesh_faces(component, lo, hi, visit);
    if (!instanced_) {
        bool here = false;
        for (size_t i = 0; i < triangle_count(); ++i) {
            const auto& t = triangle_data()[i];
            const auto& group = group_data()[t.group];
            const auto source = CollisionSource(group.source);
            if (group.component != component || (source != CollisionSource::StaticMesh && source != CollisionSource::Synthetic)) continue;
            here = true;
            show(vertex_data()[t.v[0]], vertex_data()[t.v[1]], vertex_data()[t.v[2]], pc);
        }
        return here;
    }
    const auto& view = *instanced_;
    const auto instance = [&](const alc3::Instance& in) {
        const auto& part = view.parts[in.mesh()];
        const auto* m = in.matrix;
        const bool inward = pc && (in.identity() || dot(v3(m[0], m[1], m[2]), cross(v3(m[3], m[4], m[5]), v3(m[6], m[7], m[8]))) *
                                                        in.scale.x * in.scale.y * in.scale.z > 0.f);
        if (view.meshes[in.mesh()].nodes)
            visit_alc3(part.nodes, [&](const alc3::Box& box) { return in.project(box); }, meets, [&](uint32_t first, uint32_t count) {
                for (uint32_t i = first; i < first + count; ++i) {
                    const auto& t = part.triangles[i];
                    if (CollisionSource(t.source) != CollisionSource::StaticMesh) continue;
                    show(in.world(part.vertices[t.vertex[0]]), in.world(part.vertices[t.vertex[1]]), in.world(part.vertices[t.vertex[2]]), inward);
                }
                return false;
            });
    };
    const auto of = [&](const alc3::Instance& in) {
        const auto id = in.groups[uint8_t(CollisionSource::StaticMesh)];
        return id != alc3::kNoGroup && level_groups_[id].component == component;
    };
    for (const auto& mover : instanced_movers_)
        if (mover.component == component) return instance(live_instance(mover)), true;
    bool here = false;
    if (view.instance_count)
        visit_alc3(view.tlas, [](const alc3::Box& box) { return box; }, meets, [&](uint32_t first, uint32_t count) {
            for (uint32_t i = first; i < first + count && !here; ++i)
                if (const auto& in = view.instances[view.order[i]]; of(in)) instance(in), here = true;
            return here;
        });
    return here;
}

bool CollisionGeometry::bsp_faces(const Vec3& from, const Vec3& to, const FaceVisit& visit) const {
    if (!instanced_ || !instanced_->solids || instanced_->bsp_group == alc3::kNoGroup) return false;
    const auto& view = *instanced_;
    const auto met = alc3::bsp_ray(view, from, to);
    if (!met.hit) return false;
    int32_t face = -1;
    node_triangle(met.node, add(from, mul(sub(to, from), met.time)), &face);
    if (face < 0) return false;
    const auto& node = view.bsp_nodes[face];
    Vec3 corner[3];
    for (uint32_t i = 0; i < node.triangles >> 24; ++i)
        if (bsp_triangle((node.triangles & 0xffffff) + i, corner)) visit(corner, met.normal);
    return true;
}

bool CollisionGeometry::bsp_triangle(uint32_t id, Vec3 out[3]) const {
    const auto& view = *instanced_;
    const auto* instances = view.instances;
    if (bsp_places_.empty()) {
        uint32_t first = UINT32_MAX, end = 0;
        for (uint32_t i = 0; i < view.solids->nodes; ++i) {
            const uint32_t at = view.bsp_nodes[i].triangles & 0xffffff, count = view.bsp_nodes[i].triangles >> 24;
            if (count) first = std::min(first, at), end = std::max(end, at + count);
        }
        if (first >= end) return false;
        bsp_first_ = first;
        bsp_places_.assign(end - first, UINT32_MAX);
        for (const auto* in = instances; in != instances + view.instance_count; ++in) {
            if (in->groups[uint8_t(CollisionSource::Bsp)] == alc3::kNoGroup) continue;
            const auto& mesh = view.meshes[in->mesh()];
            const auto& part = view.parts[in->mesh()];
            for (uint32_t i = 0; i < mesh.triangles; ++i) {
                const uint32_t slot = in->first_id + part.triangles[i].ordinal - first;
                if (slot < bsp_places_.size() && bsp_places_[slot] == UINT32_MAX) bsp_places_[slot] = i;
            }
        }
    }
    const uint32_t slot = id - bsp_first_;
    if (slot >= bsp_places_.size() || bsp_places_[slot] == UINT32_MAX) return false;
    const auto& in = *(std::upper_bound(instances, instances + view.instance_count, id,
                                        [](size_t i, const alc3::Instance& inst) { return i < inst.first_id; }) - 1);
    const auto& part = view.parts[in.mesh()];
    for (int c = 0; c < 3; ++c) out[c] = in.world(part.vertices[part.triangles[bsp_places_[slot]].vertex[c]]);
    return true;
}

// The face that a line met on a plane of the BSP: of those that share the plane, the one around the place.
int32_t CollisionGeometry::node_triangle(int32_t at, const Vec3& place, int32_t* of) const {
    const auto& view = *instanced_;
    int32_t found = -1;
    float best = -3.4e38f;
    for (int steps = 0; at >= 0 && steps < 4096; at = view.bsp_nodes[at].coplanar, ++steps) {
        const auto& node = view.bsp_nodes[at];
        for (uint32_t i = 0; i < node.triangles >> 24; ++i) {
            const uint32_t id = (node.triangles & 0xffffff) + i;
            Vec3 p[3];
            if (!bsp_triangle(id, p)) continue;
            const Vec3 n = normalize(cross(sub(p[1], p[0]), sub(p[2], p[0])));
            float within = 3.4e38f;  // how far inside its nearest edge
            for (int k = 0; k < 3; ++k) {
                const Vec3 edge = normalize(sub(p[(k + 1) % 3], p[k]));
                within = std::min(within, dot(cross(n, edge), sub(place, p[k])));
            }
            if (within > best) {
                best = within;
                found = int32_t(id);
                if (of && within >= 0.f) *of = at;  // 0x00f096c0 asks all edges, and names nothing when no face is there
            }
        }
    }
    return found;
}

// The PC writes the material in the check of a triangle by a line (0x00db015a) and the body in the check of the hulls
// (0x00dbb10a). A box that meets a triangle leaves neither.
void CollisionGeometry::name_materials(CollisionHit& hit, bool ray) const {
    if (!hit.hit || hit.triangle < 0 || hit.materials || hit.source < CollisionSource::StaticMesh || hit.source > CollisionSource::Sphere) return;
    const bool triangle = hit.source == CollisionSource::StaticMesh;
    const uint32_t id = uint32_t(hit.triangle);
    if (!instanced_) {
        const auto list = materials_.find(hit.component);
        if (id >= triangles_.size() || list == materials_.end()) return;
        hit.materials = reinterpret_cast<const alc3::MeshMaterials*>(list->second.data());
        if (triangle && ray && id < sections_.size()) hit.section = sections_[id];
        return;
    }
    const auto& view = *instanced_;
    if (!view.solids || id >= view.mesh_triangles) return;
    const auto* end = view.instances + view.instance_count;
    const auto& in = *(std::upper_bound(view.instances, end, id, [](uint32_t i, const alc3::Instance& one) { return i < one.first_id; }) - 1);
    if (in.materials == alc3::kNoGroup) return;
    hit.materials = reinterpret_cast<const alc3::MeshMaterials*>(view.materials + in.materials);
    if (!triangle) return;  // 0x00dba97f names the element for a box that meets a triangle too
    // One element needs no search. Else the triangle lies where the tree of the mesh put it.
    const auto& mesh = view.meshes[in.mesh()];
    const auto& part = view.parts[in.mesh()];
    hit.section = 0;
    if (hit.materials->count < 2) return;
    const auto* first = part.triangles;
    const auto* found = hit.place >= 0 ? first + (uint32_t(hit.place) - in.first_id)
                                       : std::find_if(first, first + mesh.triangles, [&](const alc3::Triangle& t) { return in.first_id + t.ordinal == id; });
    hit.section = found->section;
}

CollisionHit CollisionGeometry::line_trace(const Vec3& start, const Vec3& end,
                                           const Vec3& extent, const Object* only_component,
                                           float min_normal_z, bool cull_backfaces,
                                           SweepContact contact, const Vec3* requested_delta,
                                           const LineTraceQuery* query) const {
    perf::RootZone<perf::RootCollision> root;
    perf::Zone zone(perf::kCollision);
    return trace_level(start, end, extent, only_component, min_normal_z, cull_backfaces,
                       contact, requested_delta, query, nullptr, 0);
}

CollisionHit CollisionGeometry::trace_level(const Vec3& start, const Vec3& end, const Vec3& extent,
                                            const Object* only_component, float min_normal_z,
                                            bool cull_backfaces, SweepContact contact,
                                            const Vec3* requested_delta, const LineTraceQuery* query,
                                            const uint32_t* candidates, size_t count,
                                            alc3::ProjectionCache* projections, const ComponentTimes* times) const {
    CollisionHit hit;
    const Vec3 delta = requested_delta ? *requested_delta : sub(end, start);
    const bool ray = extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
    const auto part = query ? query->part : LineTraceQuery::Part::All;
    std::optional<ComponentTimes> local;
    if (!times && part != LineTraceQuery::Part::All) times = &local.emplace(delta, ray);
    const size_t before = query && query->hits ? query->hits->size() : 0;  // the contacts of other levels
    if (instanced_) {
        hit = query_instanced(start, delta, extent, only_component, min_normal_z,
                              cull_backfaces, false, false, contact, requested_delta, query, candidates, count, projections, nullptr, times);
    } else if (stats_.bvh_nodes) {
        float best = 1.f;
        trace_node(0, start, delta, SlabDirection(delta), extent, 1.f, &best, &hit, only_component, min_normal_z,
                   cull_backfaces, contact, requested_delta, query);
    }
    if (ray) {
        bsp_contact_at_start(hit, start, delta);
        if (query && query->hits)
            for (auto& entry : *query->hits)
                if (bsp_contact_at_start(entry, start, delta) && hit.time > 0.f) hit = entry;
    }
    if (query && query->material) {
        name_materials(hit, ray);
        if (query->hits) for (size_t i = before; i < query->hits->size(); ++i) name_materials((*query->hits)[i], ray);
    }
    // One component against another, as in query_instanced.
    if (part == LineTraceQuery::Part::Bsp || (moving_brushes_.empty() && replacement_meshes_.empty())) return hit;
    const auto time_of = [&](const CollisionHit& h) {
        return times ? times->of(h.time, h.source) : h.time;
    };
    for (const auto& brush : moving_brushes_) {
        if (!brush->admits(only_component, extent)) continue;
        if (!only_component && query &&
            !query->accepts(brush->actor, brush->component, CollisionSource::Brush)) continue;
        const auto& placed = brush->geometry();
        // The conditions of by_hull in query_instanced.
        CollisionHit candidate = contact != SweepContact::Clearance && min_normal_z <= -2.f && brush->by_hull(extent)
            ? brush->box_move(start, delta, extent)
            : placed.line_trace(start, end, extent, brush->component, min_normal_z, cull_backfaces, contact, requested_delta);
        const Vec3 facing = facing_ray(delta);
        if (ray && facing.z >= min_normal_z &&
            brush->component->package && brush->component->package->summary().is_me() &&
            ray_starts_inside(start, delta, placed.triangle_count(),
                              [&](size_t i, Vec3* out) { placed.triangle_vertices(i, out); }))
            candidate = {true, 0.f, start, facing, brush->actor, brush->component, CollisionSource::Brush, -1};
        if (!candidate.hit) continue;
        candidate.triangle = -1;
        if (query && query->hits) query->collect(candidate);
        if (!hit.hit || time_of(candidate) < time_of(hit)) hit = candidate;
    }
    for (const auto& replacement : replacement_meshes_) {
        if (only_component && only_component != replacement.first) continue;
        LineTraceQuery replacement_query = query ? *query : LineTraceQuery{};
        replacement_query.hits = nullptr;
        auto candidate = replacement.second->line_trace(start, end, extent, only_component,
            min_normal_z, cull_backfaces, contact, requested_delta, &replacement_query);
        if (!candidate.hit) continue;
        candidate.triangle = -1;
        if (query && query->hits) query->collect(candidate);
        if (!hit.hit || time_of(candidate) < time_of(hit)) hit = candidate;
    }
    return hit;
}

bool CollisionGeometry::point_check(const Vec3& location, const Vec3& extent,
                                    CollisionHit* out, bool complex, const CollisionActorFilter* filter) const {
    perf::RootZone<perf::RootCollision> root;
    perf::Zone zone(perf::kCollision);
    CollisionHit local;
    if (out) *out = CollisionHit{};
    if (instanced_) {
        LineTraceQuery query;
        query.complex = complex;
        query.filter = filter;
        // UStaticMeshComponent::PointCheck (00DBB775..00DBB79C) tests one shape: the
        // triangles for a complex check, BodySetup for the others.
        query.simple_line = query.simple_box = true;
        const auto hit = query_instanced(location, {}, extent, nullptr, -2.0f, false, true, !out,
                                         SweepContact::Any, nullptr, &query);
        if (hit.hit) {
            if (out) *out = hit;
            return true;
        }
    } else if (stats_.bvh_nodes && point_node(0, location, extent, out ? out : &local, complex, filter)) {
        return true;
    }
    for (const auto& brush : moving_brushes_) {
        if ((filter && !(*filter)(brush->actor)) || !brush->admits(nullptr, extent) ||
            !brush->point_check(location, extent, out)) continue;
        if (out) out->triangle = -1;
        return true;
    }
    for (const auto& replacement : replacement_meshes_) {
        if (!replacement.second->point_check(location, extent, out, complex, filter)) continue;
        if (out) out->triangle = -1;
        return true;
    }
    return false;
}

bool CollisionGeometry::component_box(const Object* component, Vec3* low, Vec3* high) const {
    for (const auto& mover : instanced_movers_) {
        if (mover.component != component) continue;
        const auto& box = live_instance(mover).box;
        *low = box.lo;
        *high = box.hi;
        return true;
    }
    for (const auto& brush : moving_brushes_) {
        if (brush->component != component) continue;
        const auto& placed = brush->geometry();
        *low = placed.bounds_min();
        *high = placed.bounds_max();
        return true;
    }
    return false;
}

bool CollisionGeometry::overlaps_component(const Object* component, const Vec3& location, const Vec3& extent) const {
    if (instanced_ && !instanced_movers_.empty()) {
        LineTraceQuery query;
        // The shapes of point_check. The box and the triangles of the same mesh differ.
        query.simple_line = query.simple_box = true;
        query.context = component;
        query.accept = [](const void* wanted, Object*, Object* part, CollisionSource) { return part == wanted; };
        // No static instance, so only the movers. A query for any hit would stop before them.
        const uint32_t none = 0;
        if (query_instanced(location, {}, extent, nullptr, -2.0f, false, true, false, SweepContact::Any,
                            nullptr, &query, &none, 0).hit) return true;
    }
    for (const auto& brush : moving_brushes_)
        if (brush->component == component && brush->admits(component, extent) &&
            brush->point_check(location, extent)) return true;
    return false;
}

bool CollisionGeometry::triangle_vertices(size_t index, Vec3 out[3]) const {
    if (index >= triangle_count()) return false;
    if (instanced_) return instanced_triangle(index, out);
    const Triangle& t = triangle_data()[index];
    for (int i = 0; i < 3; ++i) out[i] = vertex_data()[t.v[i]];
    return true;
}

bool CollisionGeometry::write_obj(const std::string& path) const {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "# amr collision triangles, Unreal units, Z up\n");
    for (size_t i=0;i<triangle_count();++i) {
        Vec3 corners[3];
        triangle_vertices(i, corners);
        const Vec3 &a = corners[0], &b = corners[1], &c = corners[2];
        std::fprintf(f, "v %.4f %.4f %.4f\n", double(a.x), double(a.y), double(a.z));
        std::fprintf(f, "v %.4f %.4f %.4f\n", double(b.x), double(b.y), double(b.z));
        std::fprintf(f, "v %.4f %.4f %.4f\n", double(c.x), double(c.y), double(c.z));
    }
    for (size_t i = 0; i < triangle_count(); ++i) {
        const size_t base = i * 3 + 1;
        std::fprintf(f, "f %llu %llu %llu\n", static_cast<unsigned long long>(base),
                     static_cast<unsigned long long>(base + 1),
                     static_cast<unsigned long long>(base + 2));
    }
    const bool ok = std::fclose(f) == 0;
    return ok;
}

// ---------------------------------------------------------------------------
// build()
// ---------------------------------------------------------------------------
namespace {
bool terrain_export(const Package& package, const ExportEntry& entry, Name type) {
    if (entry.object_flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) return false;
    const int32_t cls = entry.class_index;
    const uint32_t index = cls < 0 ? uint32_t(~cls) : uint32_t(cls) - 1;
    if (cls < 0) return index < package.imports().size() && package.imports()[index].name == type;
    return index < package.exports().size() && package.exports()[index].name == type;
}

int32_t terrain_int(const BodyTags& body, const char* name, int32_t fallback = 0) {
    const RawTag* tag = body.find(name);
    if (!tag) return fallback;
    return tag->type == names().make("IntProperty") && tag->size == 4 ?
        bei32(body.data + tag->value) : -1;
}

bool terrain_tessellation(int32_t value) {
    return value > 0 && value <= 16 && (value & (value - 1)) == 0;
}
} // namespace

bool package_has_terrain(const Package& package, size_t first, size_t count) {
    const Name type = names().make("Terrain");
    const auto& exports = package.exports();
    if (first >= exports.size()) return false;
    const auto begin = exports.begin() + first;
    return std::any_of(begin, begin + std::min(count, exports.size() - first),
        [&](const ExportEntry& entry) { return terrain_export(package, entry, type); });
}

bool CollisionGeometry::cook_terrain(Linker& lk, const std::string& level, alc3::Cook& cook,
                                     std::string* error) {
    using namespace alc3;
    const Package* package = nullptr;
    for (const auto& candidate : lk.packages())
        if (candidate->name() == level) { package = candidate.get(); break; }
    if (!package) {
        if (error) *error = "ALC3 terrain source absent: " + level;
        return false;
    }
    const auto& exports = package->exports();
    const Name terrain_class = names().make("Terrain");
    const Name component_class = names().make("TerrainComponent");
    auto& terrain = cook.terrain;
    uint32_t first_id = uint32_t(triangles_.size());
    const auto fail = [&](size_t index, const char* reason) {
        if (error) *error = "ALC3 terrain " + level + "." + names().str(exports[index].name) + ": " + reason;
        return false;
    };

    for (size_t i = 0; i < exports.size(); ++i) {
        if (!terrain_export(*package, exports[i], terrain_class)) continue;
        terrain.present = true;
        Object* actor = lk.resolve(package, int32_t(i) + 1);
        BodyTags body;
        if (!actor || !parse_body_tags(*package, i, actor, &body)) return fail(i, "actor tags");
        const int32_t width = terrain_int(body, "NumVerticesX");
        const int32_t height = terrain_int(body, "NumVerticesY");
        const int32_t max_tess = terrain_int(body, "MaxTesselationLevel", 4);
        const int32_t collision_tess = terrain_int(body, "CollisionTesselationLevel", 1);
        if (width < 2 || height < 2 || width > 65535 || height > 65535 ||
            !terrain_tessellation(max_tess) || !terrain_tessellation(collision_tess) ||
            collision_tess > max_tess)
            return fail(i, "heightmap dimensions or tessellation");

        Reader native(body.data + body.end, body.size - body.end);
        const uint32_t samples = native.u32();
        if (samples != uint64_t(width) * height || samples > native.remaining() / 2)
            return fail(i, "height grid length");
        const uint8_t* heights = native.here();
        native.skip(size_t(samples) * 2);
        if (native.u32() != samples || samples > native.remaining())
            return fail(i, "visibility grid length");
        const uint8_t* info = native.here();

        const RawTag* list = body.find("TerrainComponents");
        if (!list || list->type != names().make("ArrayProperty")) return fail(i, "component list");
        Reader refs(body.data + list->value, list->size);
        const uint32_t count = refs.u32();
        if (!count || count > exports.size() || uint64_t(count) * 4 != refs.remaining())
            return fail(i, "component list length");
        std::vector<uint32_t> indices;
        indices.reserve(count);
        for (uint32_t j = 0; j < count; ++j) indices.push_back(refs.u32());
        std::sort(indices.begin(), indices.end());
        if (std::adjacent_find(indices.begin(), indices.end()) != indices.end())
            return fail(i, "duplicate component reference");

        const InstanceTransform transform = actor_transform(actor);
        const float scale[] = {transform.scale.x, transform.scale.y, transform.scale.z, 1.f};
        for (uint32_t ref : indices) {
            if (!ref || ref > exports.size() || exports[ref - 1].outer != int32_t(i) + 1 ||
                !terrain_export(*package, exports[ref - 1], component_class))
                return fail(i, "invalid component reference");
            Object* component = lk.resolve(package, int32_t(ref));
            BodyTags section;
            if (!component || !parse_body_tags(*package, ref - 1, component, &section))
                return fail(ref - 1, "component tags");
            const int32_t base_x = terrain_int(section, "SectionBaseX");
            const int32_t base_y = terrain_int(section, "SectionBaseY");
            const int32_t cells_x = terrain_int(section, "TrueSectionSizeX");
            const int32_t cells_y = terrain_int(section, "TrueSectionSizeY");
            if (base_x < 0 || base_y < 0 || cells_x <= 0 || cells_y <= 0 ||
                base_x >= width || base_y >= height ||
                cells_x >= width - base_x || cells_y >= height - base_y ||
                int64_t(terrain_int(section, "SectionSizeX")) * max_tess != cells_x ||
                int64_t(terrain_int(section, "SectionSizeY")) * max_tess != cells_y)
                return fail(ref - 1, "section dimensions");

            // The cooked BV tree uses the TrueSectionSize grid at unit
            // spacing. CollisionTesselationLevel is an actor setting, not a
            // second stride into these serialized vertices.
            Reader vertices(section.data + section.end, section.size - section.end);
            const uint32_t vertex_count = vertices.u32();
            if (vertex_count != uint64_t(cells_x + 1) * (cells_y + 1) ||
                vertex_count > vertices.remaining() / sizeof(Vec3))
                return fail(ref - 1, "cooked collision vertex count");
            std::vector<Vec3> world(vertex_count);
            for (Vec3& p : world) {
                p = {vertices.f32(), vertices.f32(), vertices.f32()};
                if (!finite(p)) return fail(ref - 1, "nonfinite cooked vertex");
            }

            uint32_t group = kNoGroup;
            for (int32_t y = 0; y < cells_y; y += kTileCells) {
                for (int32_t x = 0; x < cells_x; x += kTileCells) {
                    TerrainTile tile{};
                    tile.x = uint16_t(base_x + x);
                    tile.y = uint16_t(base_y + y);
                    tile.width = uint16_t(std::min<int32_t>(kTileCells, cells_x - x));
                    tile.height = uint16_t(std::min<int32_t>(kTileCells, cells_y - y));
                    std::array<uint8_t, kTileCells * kTileCells / 4> flags{};
                    uint32_t visible = 0;
                    for (uint32_t cell = 0; cell < tile.cells(); ++cell) {
                        const uint8_t bits = terrain_cell_flags(info, width, tile.x + cell % tile.width,
                                                               tile.y + cell / tile.width, max_tess);
                        flags[cell / 4] |= bits << (2 * (cell % 4));
                        if (!(bits & kHole)) ++visible;
                    }
                    if (!visible) continue;
                    if (first_id > uint32_t(INT32_MAX) - visible * 2 ||
                        terrain.data.size() > 256u * 1024u * 1024u - 4096)
                        return fail(ref - 1, "terrain capacity");
                    if (group == kNoGroup) {
                        const uint8_t blocks = (prop_bool(component, "BlockZeroExtent", true) ? 1 : 0) |
                                               (prop_bool(component, "BlockNonZeroExtent", true) ? 2 : 0);
                        group = group_index(actor, component, CollisionSource::Terrain, blocks);
                    }
                    tile.group = group;
                    tile.offset = uint32_t(terrain.data.size());
                    tile.first_id = first_id;
                    first_id += visible * 2;
                    for (int col = 0; col < 4; ++col)
                        for (int axis = 0; axis < 3; ++axis)
                            tile.matrix[col * 3 + axis] = transform.m[col * 4 + axis] * scale[col];

                    std::array<uint16_t, (kTileCells + 1) * (kTileCells + 1)> local{};
                    std::array<Vec3, (kTileCells + 1) * (kTileCells + 1)> cooked{};
                    for (uint32_t row = 0; row <= tile.height; ++row) {
                        for (uint32_t col = 0; col <= tile.width; ++col) {
                            const size_t index = row * (tile.width + 1) + col;
                            const uint8_t* h = heights + 2 * (size_t(tile.y + row) * width + tile.x + col);
                            local[index] = uint16_t(h[0] << 8 | h[1]);
                            const Vec3 p = world[size_t(y + row) * (cells_x + 1) + x + col];
                            cooked[index] = p;
                            const Vec3 fit = tile.project(col, row, local[index]);
                            if (std::memcmp(&fit, &p, sizeof p)) tile.world_positions = 1;
                            tile.box = index ? unite(tile.box, {p, p}) : Box{p, p};
                        }
                    }
                    if (tile.world_positions) std::fill(std::begin(tile.matrix), std::end(tile.matrix), 0.f);
                    const auto* data = tile.world_positions ?
                        reinterpret_cast<const uint8_t*>(cooked.data()) :
                        reinterpret_cast<const uint8_t*>(local.data());
                    terrain.data.insert(terrain.data.end(), data, data + tile.sample_bytes());
                    terrain.data.insert(terrain.data.end(), flags.begin(), flags.begin() + (tile.cells() + 3) / 4);
                    terrain.data.resize((terrain.data.size() + 3) & ~size_t(3), 0);
                    terrain.tiles.push_back(tile);
                }
            }
        }
    }
    return true;
}

static bool decode_terrain_alpha_maps(const Object* terrain, TerrainAlphaMaps* out) {
    if (!out) return false;
    *out = TerrainAlphaMaps{};
    if (!terrain || !terrain->package || terrain->export_index < 0) return false;
    const Package* package = terrain->package;
    const size_t ei = size_t(terrain->export_index);
    if (ei >= package->exports().size()) return false;
    if (!terrain_export(*package, package->exports()[ei], names().make("Terrain"))) return false;
    BodyTags body;
    if (!parse_body_tags(*package, ei, terrain, &body)) return false;
    const int32_t width = terrain_int(body, "NumVerticesX");
    const int32_t height = terrain_int(body, "NumVerticesY");
    if (width < 2 || height < 2 || width > 65535 || height > 65535) return false;
    out->num_vertices_x = width;
    out->num_vertices_y = height;
    // Native tail: Heights (WORD grid), InfoData (BYTE grid), then AlphaMaps.
    Reader native(body.data + body.end, body.size - body.end);
    const uint64_t samples = uint64_t(width) * uint64_t(height);
    if (native.u32() != samples || samples > native.remaining() / 2 || !native.ok()) return false;
    native.skip(size_t(samples) * 2);
    if (native.u32() != samples || samples > native.remaining() || !native.ok()) return false;
    native.skip(size_t(samples));
    const uint32_t maps = native.u32();
    if (!native.ok() || maps > native.remaining() / 4) return false;
    out->maps.reserve(maps);
    for (uint32_t i = 0; i < maps; ++i) {
        const uint32_t len = native.u32();
        if (!native.ok() || len != samples || len > native.remaining()) return false;
        const uint8_t* data = native.here();
        native.skip(len);
        if (!native.ok()) return false;
        out->maps.emplace_back(data, data + len);
    }
    return true;
}

const TerrainAlphaMaps* terrain_alpha_maps(const Object* terrain) {
    if (!terrain || !terrain->package || terrain->export_index < 0 ||
        !class_named(terrain, "Terrain")) return nullptr;
    auto& package = *terrain->package;
    const auto index = size_t(terrain->export_index);
    if (const auto* cache = CollisionAssetCache::get(package)) {
        const auto found = cache->terrain.find(index);
        if (found != cache->terrain.end() && found->second.num_vertices_x) return &found->second;
        if (found != cache->terrain.end() && !package.released()) return nullptr;
    }
    if (package.released()) {
        package.report_native_export_error(index, "terrain alpha maps are unavailable after package release");
        return nullptr;
    }
    auto& decoded = CollisionAssetCache::prepare(package).terrain[index];
    if (!decode_terrain_alpha_maps(terrain, &decoded)) {
        decoded = {};
        return nullptr;
    }
    return &decoded;
}

static const MeshData* prepared_collision_mesh(const Object* mesh) {
    if (!mesh || !mesh->package || mesh->export_index < 0) return nullptr;
    const auto* cache = CollisionAssetCache::get(*mesh->package);
    if (!cache) return nullptr;
    const auto found = cache->meshes.find(size_t(mesh->export_index));
    return found == cache->meshes.end() ? nullptr : &found->second;
}

static const MeshData* prepare_collision_mesh(Linker& linker, Object* mesh) {
    if (const auto* cached = prepared_collision_mesh(mesh)) return cached;
    auto& package = *mesh->package;
    const auto index = size_t(mesh->export_index);
    if (package.released() && !package.retained_native_export_bytes(index)) {
        package.report_native_export_error(index, "static mesh collision was neither retained nor decoded before package release");
        return nullptr;
    }
    auto& decoded = CollisionAssetCache::prepare(package).meshes[index];
    decoded.ok = parse_static_mesh(linker, mesh, &decoded, true);
    decoded.body_setup = nullptr;
    if (!decoded.ok && package.released())
        package.report_native_export_error(index, "static mesh collision decode failed after package release");
    return &decoded;
}

// A v536 mesh starts with NetIndex and tags. Read only the tag list and slot table, even after
// release_bytes(). A fresh handle must still name the same file. Leave one-shot animation data intact.
static void keep_mesh_materials(Object* mesh, std::vector<CollisionAssetCache::Slot>& slots) {
    auto& pkg = *mesh->package;
    const auto& ex = pkg.exports()[size_t(mesh->export_index)];
    if (ex.serial_size <= 0 || ex.serial_offset < 0 || pkg.summary().has_state_frame(mesh->flags)) return;
    const auto size = size_t(ex.serial_size);
    std::unique_ptr<PackageFile> file;
    if (pkg.released()) {
        if (pkg.source_version() == FileVersion{}) return;
        file = PackageFile::open(pkg.source_path(), nullptr);
        if (!file || file->version() != pkg.source_version() || file->size() != pkg.file_size()) return;
    }
    size_t pos = 0;
    const auto read = [&](void* dst, size_t n) {
        const auto offset = uint64_t(ex.serial_offset) + pos;
        if (!in_range(pos, n, size) || !(file ? file->read(offset, dst, n) : pkg.read_range(offset, dst, n))) return false;
        pos += n;
        return true;
    };
    BodyTags tags;
    for (size_t n = std::min<size_t>(size, 512); ; n = std::min(size, n*2)) {
        tags.owned.resize(n);
        pos = 0;
        if (!read(tags.owned.data(), n)) return;
        if (parse_tags_at(pkg, tags.owned.data(), n, 4, &tags.tags, &tags.end)) break;
        if (n == size) return;
    }
    const bool skel = class_named(mesh, "SkeletalMesh");
    pos = tags.end + 32;  // bounds and BodySetup, or UV count and bounds
    if (!skel) {
        for (uint32_t stride : {32u, 8u}) {
            uint32_t bulk[2];
            if (!read(bulk, 8) || bulk[0] != stride || bulk[1] > (size_t(ex.serial_size)-pos)/stride) return;
            pos += bulk[1]*stride;
        }
        uint32_t header[6];  // InternalVersion, LOD count and empty raw triangles, as in me_lod
        if (!read(header, sizeof header) || header[0] != 16 || !header[1] || header[1] > 4 ||
            header[2] || header[3] || header[4] || header[5] != uint64_t(ex.serial_offset) + pos) return;
    }
    uint32_t count;
    if (!read(&count, 4) || !count || count > 4096) return;
    std::vector<CollisionAssetCache::Slot> rows(count);
    for (uint32_t i = 0; i < count; ++i) {
        int32_t row[10];
        if (!read(row, skel ? 4 : sizeof row)) return;
        rows[i] = {skel ? int32_t(i) : row[8], row[0]};
        if (!skel) {
            if (uint32_t(row[9]) > (size_t(ex.serial_size)-pos)/8) return;
            pos += size_t(row[9])*8;
        }
    }
    slots = std::move(rows);
}

Object* me_mesh_material(Linker& lk, Object* mesh, int32_t slot) {
    if (!mesh || !mesh->package || !mesh->package->summary().is_me() || slot < 0 ||
        size_t(mesh->export_index) >= mesh->package->exports().size() ||
        !(class_named(mesh, "StaticMesh") || class_named(mesh, "SkeletalMesh"))) return nullptr;
    auto [it, first] = CollisionAssetCache::prepare(*mesh->package).slots.try_emplace(size_t(mesh->export_index));
    if (first) keep_mesh_materials(mesh, it->second);
    const auto& slots = it->second;
    if (size_t(slot) < slots.size()) slot = slots[size_t(slot)].number;
    for (const auto& s : slots) if (s.number == slot) return lk.resolve(mesh->package, s.reference);
    return nullptr;
}

Object* static_mesh_first_material(Linker& linker, Object* mesh) {
    if (!mesh || !mesh->package || mesh->export_index < 0 || !class_named(mesh, "StaticMesh")) return nullptr;
    auto& package = *mesh->package;
    if (const auto* cached = prepared_collision_mesh(mesh))
        return linker.resolve(&package, cached->first_material);
    if (static_mesh_trace_slots(mesh))
        return static_mesh_trace_slot(linker, mesh, 0);
    const auto index = size_t(mesh->export_index);
    auto& materials = CollisionAssetCache::prepare(package).first_materials;
    auto it = materials.find(index);
    if (it == materials.end()) {
        // Legacy releases pre-read this field while the package is open.
        // NRM stages can also read a retained body without a package reopen.
        MeshData metadata;
        parse_static_mesh(linker, mesh, &metadata, false, true);
        it = materials.emplace(index, metadata.first_material).first;
    }
    return linker.resolve(&package, it->second);
}

void prepare_retained_collision_mesh(Linker& linker, Object* mesh) {
    if (!mesh || !mesh->package || mesh->export_index < 0 || !class_named(mesh, "StaticMesh")) return;
    const auto* decoded = prepare_collision_mesh(linker, mesh);
    if (mesh->package->released() && (!decoded || !decoded->ok))
        mesh->package->report_native_export_error(size_t(mesh->export_index),
            "breakable collision is unavailable after package release");
}

void visit_breakable_collision_meshes(Object* actor, const std::function<void(Object*)>& prepare) {
    if (!actor || !actor->props || !class_named(actor, "GameBreakableActor")) return;
    prepare(prop_object(prop_object(actor, "CollisionComponent"), "StaticMesh"));
    const auto* inner = prop_inner(find_prop(actor, "BreakableSteps"));
    const auto* type = prop_struct_type(inner);
    const auto* mesh_prop = type ? type->find_prop(names().make("BreakMesh")) : nullptr;
    const auto* steps = prop_array(actor, "BreakableSteps");
    if (!steps || !steps->data || !mesh_prop || mesh_prop->pk != PropKind::Object) return;
    const auto* rows = static_cast<const uint8_t*>(steps->data);
    const size_t stride = prop_element_stride(inner);
    for (int32_t i = 0; i < steps->num; ++i) {
        Object* replacement = nullptr;
        std::memcpy(&replacement, rows + size_t(i) * stride + mesh_prop->offset, sizeof replacement);
        prepare(replacement);
    }
}

void prepare_breakable_collision_assets(Linker& linker, Object* actor) {
    visit_breakable_collision_meshes(actor, [&](Object* mesh) {
        prepare_retained_collision_mesh(linker, mesh);
    });
}

CollisionNativeAssetMemory collision_native_asset_memory(const Package& package) {
    CollisionNativeAssetMemory memory;
    const auto* cache = CollisionAssetCache::get(package);
    if (!cache) return memory;
    for (const auto& entry : cache->terrain) {
        const auto& terrain = entry.second;
        memory.terrain_bytes += sizeof(terrain) + terrain.maps.capacity() * sizeof(std::vector<uint8_t>);
        for (const auto& map : terrain.maps) memory.terrain_bytes += map.capacity();
    }
    for (const auto& entry : cache->meshes) {
        const auto& mesh = entry.second;
        memory.breakable_mesh_bytes +=
            sizeof(mesh) + (mesh.verts.capacity() + mesh.prim_verts.capacity()) * sizeof(Vec3) +
            (mesh.tris.capacity() + mesh.prims.capacity()) * sizeof(MeshData::PrimTri);
    }
    return memory;
}

CollisionNativeAssetMemory collision_native_asset_memory(const Linker& linker) {
    CollisionNativeAssetMemory memory;
    for (const auto& package : linker.packages()) {
        const auto row = collision_native_asset_memory(*package);
        memory.terrain_bytes += row.terrain_bytes;
        memory.breakable_mesh_bytes += row.breakable_mesh_bytes;
    }
    return memory;
}

bool CollisionGeometry::build(Linker& lk, const std::vector<std::string>& level_packages,
                              std::string* error) {
    if (!build_geometry(lk, level_packages, error, true)) return false;
    bind_moving_brushes(lk, level_packages);
    return true;
}

bool CollisionGeometry::build_level(Linker& lk, const std::string& level, std::string* error) {
    if (!build_geometry(lk, {level}, error, true, true)) return false;
    bind_moving_brushes(lk, level);
    return true;
}

bool CollisionGeometry::build_me_volumes(Linker& lk, const std::string& level, std::string* error) {
    clear();
    for (size_t i = 0; i < lk.packages().size(); ++i) {
        const auto& pkg = *lk.packages()[i];
        if (pkg.name() != level || !pkg.summary().is_me()) continue;
        for (Object* polys : lk.package_exports(i)) {
            if (!class_named(polys, "Polys") || !polys->outer) continue;
            auto* actor = polys->outer->outer;
            if (!class_named(actor, "TdMoveVolume") && !class_named(actor, "TdCheckpointVolume") &&
                !class_named(actor, "TdLadderVolume") && !class_named(actor, "TdZiplineVolume")) continue;
            auto* component = prop_object(actor, "BrushComponent");
            if (!component || !parse_polys(lk, polys, actor, this, &stats_, &stats_.bad_exports,
                                            actor_transform(actor), component)) {
                if (error) *error = "cannot decode movement brush: " + actor->path();
                return false;
            }
            ++stats_.brush_models;
        }
        finalize();
        return true;
    }
    if (error) *error = "missing PC level " + level;
    return false;
}

bool CollisionGeometry::build_geometry(Linker& lk, const std::vector<std::string>& level_packages,
                                       std::string* error, bool finish_bvh, bool stable,
                                       alc3::Cook* cook, Object* only_mesh_component) {
    clear();
    // Export order survives unlink/reload slot reuse; runtime object IDs do not.
    std::vector<Object*> sorted;
    if (stable) {
        sorted=lk.objects();
        std::sort(sorted.begin(), sorted.end(), package_export_less);
    }
    const std::vector<Object*> selected = only_mesh_component
        ? std::vector<Object*>{only_mesh_component} : std::vector<Object*>{};
    const auto& objects = only_mesh_component ? selected : stable ? sorted : lk.objects();
    std::unordered_set<std::string> levels;
    for (const std::string& s : level_packages) levels.insert(s);
    if (levels.empty()) {
        if (error) *error = "no level packages named";
        return false;
    }

    std::unordered_map<Object*, Object*> polys_of_model;
    for (Object* o : objects) {
        if (!o || !o->outer || !class_named(o, "Polys")) continue;
        polys_of_model.emplace(o->outer, o);
    }

    // 1. BSP models (UModel whose outer is a ULevel).
    std::unordered_set<std::string> levels_with_bsp;
    for (Object* o : objects) {
        if (!o || !is_in_levels(o, levels) || !class_named(o, "Model")) continue;
        if (!o->outer || !class_named(o->outer, "Level")) continue;
        parse_bsp(lk, o, this, &stats_, &stats_.bad_exports, cook);
        if (o->package) levels_with_bsp.insert(o->package->name());
    }
    for (const std::string& name : level_packages)
        if (!levels_with_bsp.count(name)) notes_.push_back("level " + name + ": no BSP model");

    // 2. Fixed blocking volumes. Movable volumes are bound on activation
    // and queried using their live collision flags and transform.
    for (Object* o : objects) {
        if (!o || !is_in_levels(o, levels) || !class_named(o, "BlockingVolume")) continue;
        if (!prop_bool(o, "bStatic", true)) continue;
        Object* brush_component = prop_object(o, "BrushComponent");
        Object* model = prop_object(brush_component, "Brush");
        if (!model) model = prop_object(o, "Brush");
        if (!model) continue;
        auto it = polys_of_model.find(model);
        if (it == polys_of_model.end()) continue;
        ++stats_.brush_models;
        const bool pc = o->package->summary().is_me();
        parse_polys(lk, it->second, o, this, &stats_, &stats_.bad_exports, actor_transform(o),
                    brush_component, pc ? cook : nullptr);
    }

    size_t streaming_volumes = 0;
    for (Object* o : objects)
        if (o && is_in_levels(o, levels) && class_named(o, "LevelStreamingVolume")) ++streaming_volumes;
    if (streaming_volumes)
        notes_.push_back(std::to_string(streaming_volumes) +
                         " LevelStreamingVolume brushes are streaming volumes, not collision");

    // 3. Static meshes. Collection actors carry one 4x4 matrix per component
    //    in the cooked native tail; other components use their owner's
    //    transform.
    std::unordered_map<Object*, MeshData> mesh_cache;
    std::unordered_set<Object*> prepared_counted;
    std::unordered_set<Object*> collection_components;
    auto mesh_for = [&](Object* mesh) -> const MeshData* {
        if (!mesh) return nullptr;
        const auto* prepared = prepared_collision_mesh(mesh);
        if (!prepared && mesh->package && mesh->package->released() && mesh->export_index >= 0)
            prepared = prepare_collision_mesh(lk, mesh);
        if (prepared) {
            if (prepared->ok) {
                if (prepared_counted.insert(mesh).second) {
                    stats_.convex_hulls += prepared->convex_hulls;
                    stats_.boxes += prepared->boxes;
                    stats_.spheres += prepared->spheres;
                    stats_.sphyls += prepared->sphyls;
                }
                return prepared;
            }
            return nullptr;
        }
        auto it = mesh_cache.find(mesh);
        if (it != mesh_cache.end()) return it->second.ok ? &it->second : nullptr;
        MeshData data;
        data.parsed = true;
        {
            perf::Zone z(perf::kMeshParse);
            data.ok = parse_static_mesh(lk, mesh, &data);
        }
        auto res = mesh_cache.emplace(mesh, std::move(data));
        MeshData& stored = res.first->second;
        if (!stored.ok) return nullptr;
        stats_.convex_hulls += stored.convex_hulls;
        stats_.boxes += stored.boxes;
        stats_.spheres += stored.spheres;
        stats_.sphyls += stored.sphyls;
        return &stored;
    };
    std::map<std::tuple<Object*, unsigned, std::vector<uint32_t>>, uint32_t> local_mesh_ids;
    std::map<std::vector<int32_t>, uint32_t> material_lists;
    std::unordered_set<uint32_t> unread_hulls;
    auto add_mesh = [&](Object* mesh, Object* component, const float* matrix,
                        const Vec3& scale, bool blocks_ray, bool blocks_box, uint32_t spare = 0) {
        const MeshData* data = mesh_for(mesh);
        if (!data) {
            ++stats_.missing_meshes;
            return;
        }
        ++stats_.mesh_instances;
        const size_t mesh_before = triangles_.size();
        const bool mesh_ray = blocks_ray && (!cooked_flags_mode || !data->simple_line);
        const bool mesh_box = blocks_box && (!cooked_flags_mode || !data->simple_box);
        const bool prim_ray = blocks_ray && (!cooked_flags_mode || data->simple_line);
        const bool prim_box = blocks_box && (!cooked_flags_mode || data->simple_box);
        // Keep the kDOP for forced-complex queries even when both ordinary
        // checks select BodySetup. The aggregate never answers a complex check.
        const uint8_t mesh_policy = cooked_flags_mode ? Group::MeshPolicy
            : !mesh->package->summary().is_me() ? 0
            : (data->simple_line ? 0 : Group::RayFaces) | (data->simple_box ? 0 : Group::BoxFaces);
        const uint8_t mesh_complex = mesh_policy |
            (cooked_flags_mode && blocks_ray ? Group::KdopRay : 0) |
            (cooked_flags_mode && blocks_box ? Group::KdopBox : 0);
        const bool include_mesh = blocks_ray || blocks_box;
        const bool include_prims = prim_ray || prim_box;
        std::vector<uint32_t> dropped;  // triangles of the mesh that have no area where it stands
        uint32_t candidate = 0;
        if (include_mesh) for (const MeshData::PrimTri& t : data->tris) {
            const size_t before = triangles_.size();
            add_transformed(data->verts[size_t(t.a)], data->verts[size_t(t.b)],
                            data->verts[size_t(t.c)], matrix, scale,
                            component ? component->outer : nullptr, component,
                            CollisionSource::StaticMesh, mesh_ray, mesh_box, mesh_complex);
            if (triangles_.size() == before) dropped.push_back(candidate);
            else if (!data->materials.empty()) sections_.resize(before), sections_.push_back(t.section);
            ++candidate;
        }
        if (component && !spare && !data->materials.empty() && triangles_.size() != mesh_before) materials_[component] = data->materials;
        const size_t mesh_added = triangles_.size() - mesh_before;
        stats_.mesh_triangles += mesh_added;
        // UE3's convex face planes use the opposite winding from FaceTriData.
        // Apply the world transform's parity so mirrored instances still face outward.
        const Vec3 basis_x{matrix[0], matrix[1], matrix[2]};
        const Vec3 basis_y{matrix[4], matrix[5], matrix[6]};
        const Vec3 basis_z{matrix[8], matrix[9], matrix[10]};
        const bool mirrored = dot(cross(basis_x, basis_y), basis_z) * scale.x * scale.y * scale.z < 0.f;
        const bool flip_convex = cooked_flags_mode && !mirrored;
        const size_t prim_before = triangles_.size();
        if (include_prims) for (const MeshData::PrimTri& t : data->prims) {
            const size_t before = triangles_.size();
            const bool flip = flip_convex && t.source == CollisionSource::Convex;
            add_transformed(data->prim_verts[size_t(t.a)], data->prim_verts[size_t(flip ? t.c : t.b)],
                            data->prim_verts[size_t(flip ? t.b : t.c)], matrix, scale,
                            component ? component->outer : nullptr, component, t.source,
                            prim_ray, prim_box, mesh_policy);
            if (triangles_.size() == before) dropped.push_back(candidate);
            ++candidate;
            if (triangles_.size() == before) continue;
            switch (t.source) {
            case CollisionSource::Convex: ++stats_.convex_triangles; break;
            case CollisionSource::Box: ++stats_.box_triangles; break;
            case CollisionSource::Sphere: ++stats_.sphere_triangles; break;
            default: break;
            }
        }
        if (cook && triangles_.size() != mesh_before) {
            const unsigned mask = unsigned(include_mesh) | unsigned(include_prims) << 1 |
                                  unsigned(include_prims && flip_convex) << 2;
            const size_t count = triangles_.size() - mesh_before;
            const size_t candidates = ((mask & 1) ? data->tris.size() : 0) +
                                      ((mask & 2) ? data->prims.size() : 0);
            alc3::Placement placed{uint32_t(mesh_before), uint32_t(count), UINT32_MAX, {}, scale};
            placed.spare = spare;
            if (!data->materials.empty()) {
                const auto entry = material_lists.emplace(data->materials, uint32_t(cook->materials.size()));
                if (entry.second) cook->materials.push_back(data->materials);
                placed.materials = entry.first->second;
            }
            for (int row = 0; row < 4; ++row)
                std::copy_n(matrix + row * 4, 3, placed.matrix + row * 3);
            // ALC1 has already dropped invalid world faces. The mesh of a PC placement goes without them, and keeps its
            // hulls. Elsewhere the surviving run is baked from the authoritative list.
            if ((count == candidates || mesh->package->summary().is_me()) && candidates <= alc3::kMeshLimit) {
                auto entry = local_mesh_ids.emplace(std::make_tuple(mesh, mask, dropped), uint32_t(cook->meshes.size()));
                if (entry.second) {
                    auto& local = cook->meshes.emplace_back();
                    local.reserve(candidates);
                    auto append = [&](const auto& vertices, const auto& triangles, bool kdop) {
                        for (const auto& t : triangles) {
                            const bool flip = !kdop && flip_convex && t.source == CollisionSource::Convex;
                            local.push_back({{vertices[t.a], vertices[flip ? t.c : t.b],
                                              vertices[flip ? t.b : t.c]},
                                             kdop ? CollisionSource::StaticMesh : t.source, t.section, t.split});
                        }
                    };
                    if (mask & 1) append(data->verts, data->tris, true);
                    if (mask & 2) append(data->prim_verts, data->prims, false);
                    cook->hulls.resize(cook->meshes.size());
                    auto& hulls = cook->hulls.back();
                    if ((mask & 2) && (data->convex_hulls || data->boxes) && mesh->package->summary().is_me() &&
                        (!alc3::read_hulls(data->body_setup, "AggGeom", CollisionSource::Convex, &hulls) ||
                         !number_sides(local, (mask & 1) ? data->tris.size() : 0, flip_convex, &hulls))) {
                        hulls.clear();
                        unread_hulls.insert(entry.first->second);
                    }
                    if (!dropped.empty()) {
                        std::vector<uint32_t> now(local.size(), UINT32_MAX);
                        size_t kept = 0;
                        for (size_t i = 0; i < local.size(); ++i)
                            if (!std::binary_search(dropped.begin(), dropped.end(), uint32_t(i))) {
                                now[i] = uint32_t(kept);
                                local[kept++] = local[i];
                            }
                        local.resize(kept);
                        for (auto& hull : hulls) {
                            auto& t = hull.triangles;
                            for (uint32_t& i : t) i = now[i];
                            t.erase(std::remove(t.begin(), t.end(), UINT32_MAX), t.end());
                        }
                    }
                }
                placed.local_mesh = entry.first->second;
                cook->solids.placements_without_hulls += unsigned(unread_hulls.count(placed.local_mesh));
            }
            cook->placements.push_back(placed);
        }
        if (const char* path = std::getenv("AMR_COLLISION_CENSUS")) {
            if (FILE* f = std::fopen(path, "a")) {
                BodyTags tags; parse_body_tags(*mesh->package, size_t(mesh->export_index), mesh, &tags);
                auto flag = [&](const char* name) -> int {
                    const RawTag* t = tags.find(name);
                    return t && t->has_bool ? int(t->bool_value) : 1;
                };
                std::fprintf(f, "%s,%s,%s,%d,%d,%d,%d,%d,%d,%d,%d,%llu,%llu,%llu,%llu,%llu,%llu\n",
                    component->package->name().c_str(), component->path().c_str(), mesh->path().c_str(),
                    prop_bool(component->outer,"bCollideActors",true), prop_bool(component,"CollideActors",true),
                    prop_bool(component,"BlockActors",true), blocks_ray, blocks_box,
                    flag("UseSimpleBoxCollision"), flag("UseSimpleLineCollision"), flag("UseSimpleRigidBodyCollision"),
                    (unsigned long long)mesh_added, (unsigned long long)triangles_.size() - prim_before,
                    (unsigned long long)data->convex_hulls, (unsigned long long)data->boxes,
                    (unsigned long long)data->spheres, (unsigned long long)data->sphyls);
                std::fclose(f);
            }
        }

    };

    for (Object* o : objects) {
        if (!o || !is_in_levels(o, levels) || !class_named(o, "StaticMeshCollectionActor")) continue;
        const ScriptArray* comps = prop_array(o, "StaticMeshComponents");
        if (!comps || !comps->data || comps->num <= 0) continue;
        BodyTags tags;
        if (!parse_body_tags(*o->package, size_t(o->export_index), o, &tags)) {
            ++stats_.bad_exports;
            continue;
        }
        const uint8_t* matrices = tags.data + tags.end;
        const size_t available = tags.size - tags.end;
        if (available < size_t(comps->num) * 64) {
            ++stats_.bad_exports;
            continue;
        }
        for (int32_t i = 0; i < comps->num; ++i) {
            Object* comp = reinterpret_cast<Object* const*>(comps->data)[size_t(i)];
            if (!comp) continue;
            collection_components.insert(comp);
            Object* mesh = prop_object(comp, "StaticMesh");
            if (!mesh) continue;
            Vec3 scale = prop_vec(comp, "Scale3D", v3(1, 1, 1));
            const bool ray = prop_bool(comp, "BlockZeroExtent", true);
            const bool box = prop_bool(comp, "BlockNonZeroExtent", true);
            float m[16];
            for (int k = 0; k < 16; ++k) m[k] = bef32(matrices + size_t(i) * 64 + size_t(k) * 4);
            if (cooked_flags_mode)
                collision_compose_collection_transform(comp, m, &scale);
            add_mesh(mesh, comp, m, scale, ray, box);
        }
    }

    // The other meshes of the movers that Kismet dresses. Only a cooked image can hold them without being solid with all.
    me::MeshChoices choices;
    if (cook)
        for (size_t i = 0; i < lk.packages().size(); ++i)
            if (lk.packages()[i]->summary().is_me() && levels.count(lk.packages()[i]->name()))
                me::add_mesh_choices(lk.package_exports(i), choices);
    size_t spares = 0;

    for (Object* o : objects) {
        if (!o || !is_in_levels(o, levels)) continue;
        if (o->package->summary().is_me()) {
            if (auto* inherited = me_inherited_mesh(o)) o = inherited;
            if (!me_placed_actor(o->outer) || (o->flags & RF_ArchetypeObject)) continue;
        }
        if (!class_named(o, "StaticMeshComponent")) continue;
        if (collection_components.count(o)) continue;
        Object* mesh = prop_object(o, "StaticMesh");
        if (!mesh) continue;
        if (o->package && o->package->summary().is_me()) {
            if (class_named(o->outer, "TdTutorialCheckpoint") || class_named(o->outer, "CameraActor"))
                continue;
            float m[16], parent[3];
            collision_component_parent_transform(o->outer, o, m, parent);
            for (int k = 0; k < 3; ++k)
                for (int j = 0; j < 3; ++j) m[k*4+j] *= parent[k];
            Vec3 component_scale;
            collision_compose_collection_transform(o, m, &component_scale);
            const bool ray = prop_bool(o, "BlockZeroExtent", true), box = prop_bool(o, "BlockNonZeroExtent", true);
            add_mesh(mesh, o, m, component_scale, ray, box);
            const auto others = choices.find(o->outer);
            // Most of them are the cars of the streets, which collide with nothing.
            if (others == choices.end() || o != prop_object(o->outer, "StaticMeshComponent") || !class_named(o->outer, "InterpActor") ||
                !prop_bool(o->outer, "bCollideActors", true) || !prop_bool(o, "CollideActors", true)) continue;
            if (others->second.size() > alc3::kMostSpares) {
                if (error) *error = o->outer->path() + ": more meshes than a cooked placement can number";
                return false;
            }
            for (size_t i = 0; i < others->second.size(); ++i, ++spares)
                add_mesh(others->second[i], o, m, component_scale, ray, box, uint32_t(i) + 1);
            continue;
        }
        const InstanceTransform tr = actor_transform(o->outer);
        const Vec3 comp_scale = prop_vec(o, "Scale3D", v3(1, 1, 1));
        const Vec3 scale = v3(tr.scale.x * comp_scale.x, tr.scale.y * comp_scale.y,
                              tr.scale.z * comp_scale.z);
        const bool ray = prop_bool(o, "BlockZeroExtent", true);
        const bool box = prop_bool(o, "BlockNonZeroExtent", true);
        add_mesh(mesh, o, tr.m, scale, ray, box);
    }

    if (spares) notes_.push_back(std::to_string(spares) + " meshes that Kismet can give to movers have a spare placement");
    if (finish_bvh) finalize();
    if (stats_.missing_meshes)
        notes_.push_back(std::to_string(stats_.missing_meshes) +
                         " placed StaticMeshComponents reference a mesh with no resident export");
    if (stats_.bad_exports)
        notes_.push_back(std::to_string(stats_.bad_exports) +
                         " exports could not be parsed (counted, not fatal)");
    return true;
}

void CollisionGeometry::bind_moving_brushes(Linker& lk, const std::string& level) {
    bind_moving_brushes(lk, &level, 1);
}

void CollisionGeometry::bind_moving_brushes(Linker& lk, const std::vector<std::string>& level_names) {
    bind_moving_brushes(lk, level_names.data(), level_names.size());
}

void CollisionGeometry::bind_moving_brushes(Linker& lk, const std::string* levels, size_t level_count) {
    std::vector<Object*> actors;
    const auto& packages = lk.packages();
    const Name blocking_volume = names().make("BlockingVolume");
    for (size_t pi = 0; level_count && pi < packages.size(); ++pi) {
        if (std::find(levels, levels + level_count, packages[pi]->name()) == levels + level_count) continue;
        for (Object* actor : lk.package_exports(pi)) {
            for (const Class* cls = actor ? actor->cls : nullptr; cls; cls = cls->super_class()) {
                if (cls->name != blocking_volume) continue;
                if (!prop_bool(actor, "bStatic", true)) actors.push_back(actor);
                break;
            }
        }
    }
    bind_moving_brushes(lk, std::move(actors));
}

bool CollisionGeometry::bind_moving_brushes(Linker& lk, std::vector<Object*> actors, std::string* error) {
    moving_brushes_.clear();
    bool read = true;
    std::sort(actors.begin(), actors.end(), package_export_less);
    for (Object* actor : actors) {
        Object* component = prop_object(actor, "BrushComponent");
        if (!component) continue;
        Object* model = prop_object(component, "Brush");
        if (!model) model = prop_object(actor, "Brush");
        // Resolve only the candidate's Polys, preserving the old first-slot rule.
        Object* polys = lk.find_export_child(model, names().make("Polys"));
        if (!polys) continue;
        auto brush = std::make_unique<MovingBrush>();
        brush->actor = actor;
        brush->component = component;
        CollisionStats count;
        parse_polys(lk, polys, actor, &brush->placed, &count, &count.bad_exports,
                    InstanceTransform{}, component);
        if (count.bad_exports) {
            read = false;
            if (error) *error = "cannot read the polygons of " + actor->path();
        }
        if (!brush->placed.triangle_count()) continue;
        brush->flags = brush->placed.groups_.front();
        brush->local_vertices = brush->placed.vertices_;
        if (!actor->package || !actor->package->summary().is_me() ||
            !alc3::read_hulls(component, "BrushAggGeom", CollisionSource::Brush, &brush->hulls)) brush->hulls.clear();
        brush->geometry();
        moving_brushes_.push_back(std::move(brush));
    }
    // Older caches baked movable brushes and omitted brush components.
    // Rebind live flags and suppress their stale poses without rewriting images.
    Group* groups = level_block_ ? level_groups_ : groups_.data();
    const size_t count = level_block_ ? stats_.groups : groups_.size();
    bool named = false;
    for (size_t i = 0; i < count; ++i) {
        auto& group = groups[i];
        if (group.source != uint8_t(CollisionSource::Brush)) continue;
        if (!group.component) {
            group.component = prop_object(group.actor, "BrushComponent");
            named |= group.component != nullptr;
            bind_group_properties(group);
        }
        group.replaced_brush = std::any_of(moving_brushes_.begin(), moving_brushes_.end(),
            [&](const auto& brush) { return brush->actor == group.actor; });
    }
    if (named && level_block_) index_components();
    return read;
}

static void placed_inputs(const std::vector<Object*>& objects, const std::unordered_set<std::string>* levels,
                          std::vector<uint8_t>* out, size_t first, size_t count) {
    if (cooked_flags_mode && first == 0) {
        const char tag[] = "ea-cooked-flags-5";
        out->insert(out->end(), tag, tag + sizeof(tag));
    }

    const bool stable = !levels;
    auto bytes = [&](const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p); out->insert(out->end(), b, b+n);
    };
    auto u32 = [&](uint32_t n) { for(int i=0;i<4;++i) out->push_back(uint8_t(n>>(i*8))); };
    auto ref = [&](Object* o) {
        if (!stable) { u32(o ? o->id : 0); return; }
        const std::string path = o ? o->path() : "";
        u32(uint32_t(path.size())); bytes(path.data(), path.size());
    };
    const auto volume = names().make("BlockingVolume");
    const auto mesh_component = names().make("StaticMeshComponent");
    const auto collection = names().make("StaticMeshCollectionActor");
    enum { Other, Volume, Mesh, Collection };
    // Consecutive exports usually share a class. A single cached role avoids
    // building a fresh hash table for every short slice of the placement key.
    const Class* previous = nullptr;
    int role = Other;
    const size_t last = first + std::min(count, objects.size() - first);
    for (size_t index = first; index < last; ++index) {
        Object* o = objects[index];
        if (!o || !o->cls || (!stable && !is_in_levels(o, *levels))) continue;
        if (o->package && o->package->summary().is_me()) {
            if (auto* inherited = me_inherited_mesh(o)) o = inherited;
            if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
        }
        if (o->cls != previous) {
            previous = o->cls;
            role = Other;
            // Mesh component determines the transform even if another class
            // in the chain also participates in the key.
            for (const Class* c = o->cls; c; c = c->super_class()) {
                if (c->name == mesh_component) { role = Mesh; break; }
                if (c->name == volume) role = Volume;
                if (c->name == collection) role = Collection;
            }
        }
        if (role == Other) continue;
        ref(o);
        const InstanceTransform tr=actor_transform(role == Mesh ? o->outer : o);
        bytes(tr.m,sizeof tr.m); bytes(&tr.scale,sizeof tr.scale);
        const Vec3 scale=prop_vec(o,"Scale3D",v3(1,1,1)); bytes(&scale,sizeof scale);
        u32(prop_bool(o,"BlockZeroExtent",true)); u32(prop_bool(o,"BlockNonZeroExtent",true));
        for (const char* name : {"BrushComponent","Brush","StaticMesh"}) ref(prop_object(o,name));
        const ScriptArray* comps=prop_array(o,"StaticMeshComponents");
        const int count=comps && comps->data && comps->num>0 ? comps->num : 0;
        u32(uint32_t(count));
        auto** components = count ? static_cast<Object**>(comps->data) : nullptr;
        for (int i = 0; i < count; ++i) ref(components[i]);
        if (cooked_flags_mode) {
            for (int i = 0; i < count; ++i) {
                if (!components[i] || !collection_has_extra_relative_transform(components[i])) continue;
                // Old cache entries remain valid for collections whose saved
                // matrix was already used with the entire relative transform.
                const char tag[] = "collection-relative-transform-1";
                bytes(tag, sizeof tag);
                u32(uint32_t(i));
                const Rot3 rotation = prop_rot(components[i], "Rotation");
                const Vec3 translation = prop_vec(components[i], "Translation", {});
                const float scale = prop_float(components[i], "Scale", 1.f);
                bytes(&rotation, sizeof rotation);
                bytes(&translation, sizeof translation);
                bytes(&scale, sizeof scale);
            }
        }
    }
}

void collision_level_inputs(const std::vector<Object*>& exports, std::vector<uint8_t>* out, size_t first, size_t count) {
    placed_inputs(exports, nullptr, out, first, count);
}

void collision_cache_inputs(Linker& lk, const std::vector<std::string>& level_names,
                            std::vector<uint8_t>* out, bool stable, size_t first, size_t count) {
    std::unordered_set<std::string> levels;
    std::vector<Object*> sorted;
    const auto* objects = &lk.objects();
    if (stable && level_names.size() == 1) {
        // The linker's export table is already in the stable key's exact
        // order for an unambiguous single package.
        const std::vector<Object*>* exports = nullptr;
        bool duplicate = false;
        for (size_t i = 0; i < lk.packages().size(); ++i) {
            if (lk.packages()[i]->name() != level_names.front()) continue;
            if (exports) { duplicate = true; break; }
            exports = &lk.package_exports(i);
        }
        if (!duplicate) objects = exports ? exports : &sorted;
    }
    if (objects == &lk.objects()) levels.insert(level_names.begin(), level_names.end());
    if (stable && objects == &lk.objects()) {
        for (auto* o : lk.objects()) if (is_in_levels(o, levels)) sorted.push_back(o);
        std::stable_sort(sorted.begin(), sorted.end(), [](const Object* a, const Object* b) {
            return a->export_index < b->export_index;
        });
        objects = &sorted;
    }
    placed_inputs(*objects, stable ? nullptr : &levels, out, first, count);
}

bool cached_static_mesh_bounds(const Object* mesh, Vec3& center, Vec3& extent) {
    if (!mesh || !mesh->package || mesh->export_index < 0) return false;
    const auto& bounds = mesh->package->static_mesh_bounds_;
    const auto found = bounds.find(size_t(mesh->export_index));
    if (found == bounds.end() || !found->second) return false;
    const auto& values = *found->second;
    center = {values[0], values[1], values[2]};
    extent = {values[3], values[4], values[5]};
    return true;
}

bool collision_static_mesh_bounds(Object* mesh, Vec3& center, Vec3& extent) {
    if (!class_named(mesh, "StaticMesh") || !mesh->package || mesh->export_index < 0) return false;
    auto& pkg = *mesh->package;
    const size_t index = size_t(mesh->export_index);
    if (index >= pkg.exports().size()) return false;
    if (pkg.released()) {
        if (cached_static_mesh_bounds(mesh, center, extent)) return true;
        pkg.report_native_export_error(index, "static mesh bounds were not cached before package release");
        return false;
    }
    auto [entry, first_read] = pkg.static_mesh_bounds_.try_emplace(index);
    if (!first_read) return cached_static_mesh_bounds(mesh, center, extent);

    BodyTags tags;
    if (!parse_body_tags(pkg, index, mesh, &tags, false)) return false;
    uint8_t native[24];
    const uint8_t* bounds = tags.data + tags.end;
    if (!in_range(tags.end, sizeof native, tags.size)) {
        const auto& ex = pkg.exports()[index];
        if (!in_range(tags.end, sizeof native, size_t(ex.serial_size)) ||
            !pkg.read_range(uint64_t(ex.serial_offset) + tags.end, native, sizeof native)) return false;
        bounds = native;
    }
    CollisionAssetCache::seed_bounds(pkg, index, bounds);
    return cached_static_mesh_bounds(mesh, center, extent);
}

void CollisionAssetCache::seed_bounds(Package& package, size_t index, const uint8_t* bounds) {
    Reader r(bounds, 24, package.summary().big_endian());
    const Vec3 origin{r.f32(), r.f32(), r.f32()};
    const Vec3 size{r.f32(), r.f32(), r.f32()};
    if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z) ||
        !std::isfinite(size.x) || !std::isfinite(size.y) || !std::isfinite(size.z) ||
        size.x < 0.f || size.y < 0.f || size.z < 0.f) return;
    package.static_mesh_bounds_[index] =
        std::array<float, 6>{origin.x, origin.y, origin.z, size.x, size.y, size.z};
}

void prepare_breakable_mesh_bounds(Object* actor) {
    if (!actor || !actor->props || !class_named(actor, "GameBreakableActor")) return;
    Vec3 center{}, extent{};
    auto* mesh = prop_object(prop_object(actor, "CollisionComponent"), "StaticMesh");
    collision_static_mesh_bounds(mesh, center, extent);
}

bool has_native_collision_inputs(const Object* o) {
    return class_named(o, "AliceBlockPuzzleBoard") || class_named(o, "GameBreakableActor") ||
           class_named(o, "Terrain");
}

void prepare_puzzle_board_bounds(Object* actor) {
    if (!actor || !actor->props || !class_named(actor, "AliceBlockPuzzleBoard") ||
        (actor->flags & (RF_ClassDefaultObject | RF_ArchetypeObject))) return;
    auto* component = prop_object(actor, "StaticMeshComponent");
    if (!component || !component->props) return;
    const auto* bounds = find_prop(component, "Bounds");
    const auto* type = prop_struct_type(bounds);
    if (!type) return;
    const auto* origin = type->find_prop(names().make("Origin"));
    const auto* box = type->find_prop(names().make("BoxExtent"));
    if (!origin || !box || origin->size() != sizeof(Vec3) || box->size() != sizeof(Vec3)) return;

    Vec3 center{}, extent{};
    if (!collision_static_mesh_bounds(prop_object(component, "StaticMesh"), center, extent)) return;
    float matrix[16], parent_scale[3];
    collision_component_parent_transform(actor, component, matrix, parent_scale);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) matrix[i * 4 + j] *= parent_scale[i];
    Vec3 scale{};
    collision_compose_collection_transform(component, matrix, &scale);
    center = transform_collision_point<4>(matrix, scale, center);
    const Vec3 dx = {std::abs(extent.x * scale.x * matrix[0]),
                     std::abs(extent.y * scale.y * matrix[4]),
                     std::abs(extent.z * scale.z * matrix[8])};
    const Vec3 dy = {std::abs(extent.x * scale.x * matrix[1]),
                     std::abs(extent.y * scale.y * matrix[5]),
                     std::abs(extent.z * scale.z * matrix[9])};
    const Vec3 dz = {std::abs(extent.x * scale.x * matrix[2]),
                     std::abs(extent.y * scale.y * matrix[6]),
                     std::abs(extent.z * scale.z * matrix[10])};
    const Vec3 world_extent = {dx.x + dx.y + dx.z, dy.x + dy.y + dy.z, dz.x + dz.y + dz.z};

    // GetCenterLoc reads the world origin and box extent. Using the actor
    // pivot alone here gives GetLength a room-sized value for an offset mesh.
    auto* data = component->props + bounds->offset;
    std::memcpy(data + origin->offset, &center, sizeof center);
    std::memcpy(data + box->offset, &world_extent, sizeof world_extent);
}

bool collision_actor_transform(Object* actor, float matrix[16], float scale[3], bool use_pivot) {
    const InstanceTransform t = actor_transform(actor, use_pivot);
    std::memcpy(matrix, t.m, sizeof t.m);
    scale[0] = t.scale.x;
    scale[1] = t.scale.y;
    scale[2] = t.scale.z;
    return actor != nullptr;
}

void collision_component_parent_transform(Object* owner, Object* component, float matrix[16], float scale[3]) {
    collision_actor_transform(owner, matrix, scale);
    // UE3 clears the inherited translation before composing the component
    // transform. The component translation still uses the retained parent basis.
    if (prop_bool(component, "AbsoluteTranslation", false)) {
        matrix[12] = matrix[13] = matrix[14] = 0.f;
    }

    const bool absolute_scale = prop_bool(component, "AbsoluteScale", false);
    const bool absolute_rotation = prop_bool(component, "AbsoluteRotation", false);
    if (!absolute_scale && !absolute_rotation) return;
    for (int row = 0; row < 3; ++row) {
        auto* basis = matrix + 4 * row;
        Vec3 axis{basis[0] * scale[row], basis[1] * scale[row], basis[2] * scale[row]};
        const float length_squared = dot(axis, axis);
        if (absolute_scale && length_squared >= 1e-8f)
            axis = mul(axis, 1.f / detmath::sqrt(length_squared));
        if (absolute_rotation) {
            const float length = detmath::sqrt(dot(axis, axis));
            basis[0] = basis[1] = basis[2] = 0.f;
            basis[row] = length;
        } else {
            basis[0] = axis.x;
            basis[1] = axis.y;
            basis[2] = axis.z;
        }
        scale[row] = 1.f;
    }
}

void collision_compose_collection_transform(Object* component, float matrix[16], Vec3* scale) {
    const float scalar = prop_float(component, "Scale", 1.f);
    *scale = mul(prop_vec(component, "Scale3D", {1.f, 1.f, 1.f}), scalar);
    const Rot3 rotation = prop_rot(component, "Rotation");
    const Vec3 translation = prop_vec(component, "Translation", {});
    if (translation.x != 0.f || translation.y != 0.f || translation.z != 0.f) {
        for (int col = 0; col < 4; ++col)
            matrix[12 + col] += translation.x * matrix[col] +
                                translation.y * matrix[4 + col] +
                                translation.z * matrix[8 + col];
    }
    if (rotation.pitch || rotation.yaw || rotation.roll) {
        float axes[3][3];
        rot_axes(rotation.pitch, rotation.yaw, rotation.roll, axes[0], axes[1], axes[2]);
        float basis[3][4];
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 4; ++col)
                basis[row][col] = axes[row][0] * matrix[col] +
                                  axes[row][1] * matrix[4 + col] +
                                  axes[row][2] * matrix[8 + col];
        std::memcpy(matrix, basis, sizeof basis);
    }

}

size_t collision_collection_matrices(Object* collection_actor, std::vector<float>* matrices) {
    if (!collection_actor || !collection_actor->package || collection_actor->export_index < 0)
        return 0;
    const ScriptArray* comps = prop_array(collection_actor, "StaticMeshComponents");
    if (!comps || !comps->data || comps->num <= 0) return 0;
    BodyTags tags;
    if (!parse_body_tags(*collection_actor->package, size_t(collection_actor->export_index),
                         collection_actor, &tags))
        return 0;
    const size_t available = tags.end <= tags.size ? tags.size - tags.end : 0;
    if (available < size_t(comps->num) * 64) return 0;
    const size_t count = size_t(comps->num);
    if (matrices) {
        matrices->reserve(matrices->size() + count * 16);
        for (size_t i = 0; i < count; ++i) {
            for (int k = 0; k < 16; ++k)
                matrices->push_back(bef32(tags.data + tags.end + i * 64 + size_t(k) * 4));
        }
    }
    return count;
}


void CollisionGeometry::remove_objects(const ObjectSet& removed) {
    mover_window_.batch = 0;
    mover_list_.mark = 0;
    sweep_cache_.reset();
    replacement_meshes_.erase(std::remove_if(replacement_meshes_.begin(), replacement_meshes_.end(),
        [&](const auto& mesh) { return removed.count(mesh.first) || removed.count(mesh.first->outer); }),
        replacement_meshes_.end());
    spare_movers_.erase(std::remove_if(spare_movers_.begin(), spare_movers_.end(),
        [&](const auto& spare) { return removed.count(spare.component) || removed.count(spare.component->outer); }),
        spare_movers_.end());
    erase_keys(mesh_choices_, removed);
    moving_brushes_.erase(std::remove_if(moving_brushes_.begin(), moving_brushes_.end(),
        [&](const auto& brush) { return removed.count(brush->actor) || removed.count(brush->component); }),
        moving_brushes_.end());
    // Rows and batches go with their mover.
    size_t kept = 0;
    for (size_t i = 0; i < instanced_movers_.size(); ++i) {
        const auto& mover = instanced_movers_[i];
        if (removed.count(mover.actor) || removed.count(mover.component) ||
            removed.count(mover.component->outer)) continue;
        if (kept != i) {
            instanced_movers_[kept] = std::move(instanced_movers_[i]);
            mover_rows_[kept] = mover_rows_[i];
            mover_batches_[kept] = mover_batches_[i];
        }
        ++kept;
    }
    instanced_movers_.erase(instanced_movers_.begin() + ptrdiff_t(kept), instanced_movers_.end());
    mover_rows_.erase(mover_rows_.begin() + ptrdiff_t(kept), mover_rows_.end());
    mover_batches_.resize(kept);
    if (level_block_) {
        bool left = false;
        for (size_t i = 0; i < stats_.groups; ++i) {
            Group& group = level_groups_[i];
            if (removed.count(group.actor) || removed.count(group.component)) {
                left |= group.component != nullptr;
                group = Group{};
                group.blocks = 0;
            }
        }
        if (left) forget_components(removed);
        return;
    }
    std::vector<uint32_t> group_map(groups_.size(), UINT32_MAX);
    std::vector<Group> groups;
    for (size_t i = 0; i < groups_.size(); ++i) {
        const auto& g = groups_[i];
        if (removed.count(g.actor) || removed.count(g.component)) continue;
        group_map[i] = uint32_t(groups.size()); groups.push_back(g);
    }
    if (groups.size() == groups_.size()) return; // no mutation: cached bytes stay identical
    std::vector<uint32_t> vertex_map(vertices_.size(), UINT32_MAX);
    std::vector<Vec3> vertices;
    std::vector<Triangle> triangles;
    std::vector<uint8_t> sections;
    sections_.resize(triangles_.size());
    stats_ = CollisionStats{};
    for (size_t i = 0; i < triangles_.size(); ++i) {
        Triangle t = triangles_[i];
        if (group_map[t.group] == UINT32_MAX) continue;
        sections.push_back(sections_[i]);
        t.group = group_map[t.group];
        for (uint32_t& v : t.v) {
            if (vertex_map[v] == UINT32_MAX) {
                vertex_map[v] = uint32_t(vertices.size()); vertices.push_back(vertices_[v]);
            }
            v = vertex_map[v];
        }
        switch (CollisionSource(groups[t.group].source)) {
        case CollisionSource::Bsp: ++stats_.bsp_triangles; break;
        case CollisionSource::Brush: ++stats_.brush_triangles; break;
        case CollisionSource::StaticMesh: ++stats_.mesh_triangles; break;
        default: ++stats_.convex_triangles; break;
        }
        triangles.push_back(t);
    }
    vertices_.swap(vertices); triangles_.swap(triangles); groups_.swap(groups); sections_.swap(sections);
    for (auto it = materials_.begin(); it != materials_.end();) it = removed.count(it->first) ? materials_.erase(it) : std::next(it);
    finalize();
}

bool CollisionGeometry::has_mesh_replacement(const Object* component) const {
    return std::any_of(replacement_meshes_.begin(), replacement_meshes_.end(),
                       [&](const auto& entry) { return entry.first == component; });
}

bool CollisionGeometry::replace_static_mesh(Linker& lk, Object* component) {
    if (!component || !component->package || !class_named(component, "StaticMeshComponent")) return false;
    auto replacement = std::make_unique<CollisionGeometry>();
    if (!replacement->build_geometry(lk, {component->package->name()}, nullptr, true, false,
                                     nullptr, component) || replacement->stats().missing_meshes) return false;
    for (auto& entry : replacement_meshes_) {
        if (entry.first != component) continue;
        entry.second = std::move(replacement);
        return true;
    }
    replacement_meshes_.emplace_back(component, std::move(replacement));
    return true;
}

bool CollisionGeometry::append_level(Linker& lk, const std::string& level, std::string* error) {
    if(level_block_) throw std::logic_error("ALC1 geometry is immutable; drop its level instead");
    {
        CollisionGeometry next;
        // The temporary level is merged immediately; its own BVH would be
        // discarded before a single query. Build only the resident combined tree.
        if (!next.build_geometry(lk, {level}, error, false)) return false;
        next.bind_moving_brushes(lk, level);
        const size_t previous_brushes = moving_brushes_.size();
        for (auto& brush : next.moving_brushes_) moving_brushes_.push_back(std::move(brush));
        std::inplace_merge(moving_brushes_.begin(), moving_brushes_.begin() + previous_brushes,
                           moving_brushes_.end(), [](const auto& a, const auto& b) {
                               return package_export_less(a->actor, b->actor);
                           });
        // Script/audio-only levels add nothing. Rebuilding the resident BVH here
        // was O(resident triangles log triangles) for each empty streamed level.
        if (next.triangles_.empty() && next.vertices_.empty() && next.groups_.empty()) return true;
        const uint32_t vb = uint32_t(vertices_.size()), gb = uint32_t(groups_.size());
        // These counts are known. Avoid geometric growth followed by a
        // shrink copy at every streamed append (millions of triangles).
        vertices_.reserve(vertices_.size() + next.vertices_.size());
        if (!next.sections_.empty()) {
            sections_.resize(triangles_.size());
            sections_.insert(sections_.end(), next.sections_.begin(), next.sections_.end());
        }
        for (auto& [component, list] : next.materials_) materials_[component] = std::move(list);
        triangles_.reserve(triangles_.size() + next.triangles_.size());
        vertices_.insert(vertices_.end(), next.vertices_.begin(), next.vertices_.end());
        groups_.insert(groups_.end(), next.groups_.begin(), next.groups_.end());
        for (Triangle t : next.triangles_) {
            for (uint32_t& v : t.v) v += vb;
            t.group += gb; triangles_.push_back(t);
        }
        stats_.bsp_triangles += next.stats_.bsp_triangles;
        stats_.brush_triangles += next.stats_.brush_triangles;
        stats_.mesh_triangles += next.stats_.mesh_triangles;
        stats_.convex_triangles += next.stats_.convex_triangles;
    } // Release the copied level geometry and its dedup table before BVH scratch.
    finalize();
    return true;
}

}  // namespace amr
