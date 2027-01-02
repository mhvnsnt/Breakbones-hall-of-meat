#pragma once

// ALC3 disk records and host-only cook input. All disk references are indices.
#include "bsp_check.h"
#include "collision.h"
#include "hull_check.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>

namespace amr {
template <int Stride>
inline Vec3 transform_collision_point(const float* m, const Vec3& scale, const Vec3& p) {
    const float x = p.x * scale.x, y = p.y * scale.y, z = p.z * scale.z;
    return {x * m[0] + y * m[Stride] + z * m[2 * Stride] + m[3 * Stride],
            x * m[1] + y * m[Stride + 1] + z * m[2 * Stride + 1] + m[3 * Stride + 1],
            x * m[2] + y * m[Stride + 2] + z * m[2 * Stride + 2] + m[3 * Stride + 2]};
}

namespace alc3 {
constexpr uint32_t kHeader = 160;
constexpr uint32_t kTerrainVersion = 4;
constexpr const char* kTerrainAlgorithm = "level-collision-3-terrain-1";
// The levels of Mirror's Edge also carry the solids that the PC checks a box against: SolidCounts and its arrays.
// Version 6 added the materials: MeshMaterials and the three fields that point at them. Version 5 had the solids only.
// Version 7 keeps the arrays of a mesh together: vertices, nodes, triangles, up to 4 bytes. A mesh of kSharedBytes or more
// lies behind the front of the file, so that a loader can compare it with one that another level brought.
constexpr uint32_t kSolidsVersion = 7;
constexpr const char* kSolidsAlgorithm = "level-collision-7";
constexpr const char* kSolidsTerrainAlgorithm = "level-collision-7-terrain-1";
constexpr uint32_t kSharedBytes = 4096;
inline bool old_solids(uint32_t version) { return version == 5 || version == 6; }
inline bool valid_version(unsigned format, uint32_t version) {
    return version == format || (format == 3 && (version == kTerrainVersion || version == kSolidsVersion));
}
// The key says which version its image must have.
bool key_wants_solids(const std::vector<uint8_t>& key);
constexpr uint32_t kCornerHashOffset = 120;
constexpr uint32_t kCountShift = 29;
constexpr uint32_t kIndexMask = (1u << kCountShift) - 1;
constexpr uint32_t kTriangleLimit = 1u << 24;
constexpr uint32_t kMeshLimit = 1u << 16;
constexpr uint32_t kIdentity = 0x80000000u;
// A spare placement: a mesh that Kismet can give to a mover later. Its number stands above the index of the mesh.
constexpr uint32_t kSpareShift = 24, kMostSpares = 127;
constexpr uint32_t kNoGroup = UINT32_MAX;
constexpr uint32_t kSources = uint8_t(CollisionSource::Synthetic) + 1;
struct Box { Vec3 lo, hi; };
struct Node {
    Box box;
    uint32_t link;
    uint32_t index() const { return link & kIndexMask; }
    uint32_t count() const { return link >> kCountShift; }
};
// `section`: the element of the mesh that a kDOP triangle belongs to, 0 for the others.
// split(): the shape of the kDOP tree of the PC. Its leaves follow each other in the order of the package. The first triangle
// of a leaf has the height of the node that divides it from the leaf before, the others and the first of all have 0.
struct Triangle {
    uint16_t vertex[3], ordinal;
    uint8_t source : 4, split_low : 4;
    uint8_t section : 7, split_high : 1;
    uint32_t split() const { return split_low | uint32_t(split_high) << 4; }
    void set_split(uint32_t height) { split_low = height & 15, split_high = height >> 4 & 1; }
};
constexpr uint32_t kMostSplit = 31, kMostSection = 127, kKdopLeaf = 5;
struct Mesh {
    uint8_t hash[16];
    uint32_t vertex, vertices, triangle, triangles, node, nodes;
};
// Behind the key of version 7. The checksum of the header covers the front only, each shared mesh has its own (kSums).
struct Front { uint32_t bytes, shared; };
inline size_t mesh_bytes(const Mesh& mesh) {
    return (size_t(mesh.vertices) * sizeof(Vec3) + size_t(mesh.nodes) * sizeof(Node) +
            size_t(mesh.triangles) * sizeof(Triangle) + 3) & ~size_t(3);
}
// The arrays of one mesh, wherever they are.
struct Part {
    const Vec3* vertices = nullptr;
    const Node* nodes = nullptr;
    const Triangle* triangles = nullptr;
    Part() = default;
    Part(const uint8_t* bytes, const Mesh& mesh)
        : vertices(reinterpret_cast<const Vec3*>(bytes)), nodes(reinterpret_cast<const Node*>(vertices + mesh.vertices)),
          triangles(reinterpret_cast<const Triangle*>(nodes + mesh.nodes)) {}
};
// A box that moves against the triangles of a mesh, in the space of the mesh. `reach`: half the size of the box around it there.
struct MovingBox { const Vec3 (&axes)[3]; Vec3 from, to, half, reach; };
// The kDOP tree of the PC over the triangles of one mesh, made again from their split(). Making it reads the whole mesh.
struct FaceTree {
    const Triangle* of = nullptr;  // the triangles it was made for
    std::vector<uint16_t> at;      // place of each in `of`, by its number in the package
    std::vector<Node> nodes;       // depth first. A leaf counts its triangles and has the number of the first, the others that of
                                   // the second child. Empty: the cook left no tree.
    // Makes the tree of another mesh in the memory of the last one. Only a mesh larger than all before takes more.
    void make(const Part& part, uint32_t triangles);
    // The walk of the PC (0x00dbab60): the contact it ends with and its place in `of`, UINT32_MAX for none.
    void walk(const Part& part, const MovingBox& box, HullAnswer* met, uint32_t* which) const;
};
struct Instance {
    Box box;
    float matrix[12];
    Vec3 scale;
    uint32_t mesh_flags, first_id;  // first_id: also the place of its first rank
    uint32_t materials;             // word in the material lists, kNoGroup without one. Before version 6 a second first_id
    uint32_t groups[kSources];
    bool identity() const { return (mesh_flags & kIdentity) != 0; }
    uint32_t mesh() const { return mesh_flags & ((1u << kSpareShift) - 1); }
    uint32_t spare() const { return (mesh_flags & ~kIdentity) >> kSpareShift; }
    Vec3 world(const Vec3& p) const {
        return identity() ? p : transform_collision_point<3>(matrix, scale, p);
    }
    Box project(const Box& box) const;
};
static_assert(sizeof(Box) == 24 && sizeof(Node) == 28 && sizeof(Triangle) == 10 &&
              sizeof(Mesh) == 40 && sizeof(Instance) == 128, "ALC3 disk ABI");

inline Box Instance::project(const Box& box) const {
    if (identity()) return box;
    // Endpoint form of center +/- |A| * half extent. Select the minimizing
    // and maximizing corner per world axis and evaluate in the same float
    // operation order as world(). The selected endpoints bound even rounded
    // leaf coordinates by monotonicity, including cancellation at large offsets.
    const Vec3 lo{box.lo.x * scale.x, box.lo.y * scale.y, box.lo.z * scale.z};
    const Vec3 hi{box.hi.x * scale.x, box.hi.y * scale.y, box.hi.z * scale.z};
    const Vec3 a{std::min(lo.x, hi.x), std::min(lo.y, hi.y), std::min(lo.z, hi.z)};
    const Vec3 b{std::max(lo.x, hi.x), std::max(lo.y, hi.y), std::max(lo.z, hi.z)};
    float low[3], high[3];
    for (int i = 0; i < 3; ++i) {
        const float x = matrix[i], y = matrix[i + 3], z = matrix[i + 6];
        low[i] = (x < 0 ? b.x : a.x) * x + (y < 0 ? b.y : a.y) * y +
                 (z < 0 ? b.z : a.z) * z + matrix[i + 9];
        high[i] = (x < 0 ? a.x : b.x) * x + (y < 0 ? a.y : b.y) * y +
                  (z < 0 ? a.z : b.z) * z + matrix[i + 9];
    }
    return {{low[0], low[1], low[2]}, {high[0], high[1], high[2]}};
}

inline bool finite(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline bool encloses(const Box& outer, const Box& inner) {
    return outer.lo.x <= inner.lo.x && outer.lo.y <= inner.lo.y && outer.lo.z <= inner.lo.z &&
           outer.hi.x >= inner.hi.x && outer.hi.y >= inner.hi.y && outer.hi.z >= inner.hi.z;
}
inline Box unite(const Box& a, const Box& b) {
    return {{std::min(a.lo.x, b.lo.x), std::min(a.lo.y, b.lo.y), std::min(a.lo.z, b.lo.z)},
            {std::max(a.hi.x, b.hi.x), std::max(a.hi.y, b.hi.y), std::max(a.hi.z, b.hi.z)}};
}
inline uint32_t rank_at(const uint8_t* ranks, uint32_t i) {
    const uint8_t* p = ranks + size_t(i) * 3;
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16;
}

// What a mesh of the package wears by itself: references of that package, as its file has them. The live component may
// override each of them. The first list of a level is that of its BSP (mesh -1), which the nodes point into.
struct MeshMaterials {
    static constexpr uint32_t kMost = 255;
    int32_t mesh, body;  // the export of the StaticMesh and its RB_BodySetup
    uint32_t count;      // of the elements of its first level of detail; their references follow
    const int32_t* list() const { return reinterpret_cast<const int32_t*>(this + 1); }
};
static_assert(sizeof(MeshMaterials) == 12, "ALC3 materials disk ABI");

struct SolidCounts {
    enum : uint32_t { RootOutside = 1, Terrain = 2 };
    uint32_t bytes, flags;  // bytes: of the whole section
    uint32_t nodes, leaves, planes, hulls, vectors, triangles;
    // For the report of a cook. The first is of placements whose triangles are baked, or whose hulls could not be read:
    // they have none here and are checked by triangle.
    uint32_t placements_without_hulls, hulls_without_triangle;
    uint32_t material_words;  // of all lists
};
// Node of the level BSP. Children and coplanar: -1 none.
struct BspNode {
    BspPlane plane;
    int16_t child[2], coplanar, leaf;  // behind and in front of the plane; the hull of the solid leaf below, -1 none
    uint32_t triangles;                // id of the first in the level, count above bit 24
    uint16_t material;                 // in the list of the BSP
    uint8_t vertices, flags;
    bool divides() const { return vertices && !(flags & 0x21); }  // solid behind, open in front (PC 0x00f0b460)
};
struct BspLeaf { Box box; uint32_t first, count; };  // in the list of planes
constexpr uint16_t kTurned = 0x8000;                 // plane of a leaf: a node, with this bit its other side
struct MeshHulls { uint32_t first, count; };
// One ConvexElem of a body or a brush, with the numbers of the package. Points, faces and edges follow each other in
// the vectors. When a mesh has hulls it has all of them.
struct Hull {
    Box box;
    uint32_t vectors, triangle;  // the first of each
    uint16_t points, faces, edges, triangles;
    uint8_t source, reserved[3];
};
static_assert(sizeof(SolidCounts) == 44 && sizeof(BspNode) == 32 && sizeof(BspLeaf) == 32 && sizeof(Hull) == 44,
              "ALC3 solids disk ABI");

struct LocalHull {
    Box box;
    std::vector<Vec3> points, faces, edges;
    std::vector<std::array<int32_t, 3>> sides;  // FaceTriData
    std::vector<uint32_t> triangles;            // of the mesh
    CollisionSource source;
    bool flat = false;  // it has no planes
};
// Every ConvexElem in the aggregate `property` of a BodySetup or a BrushComponent, then every BoxElem of a
// mesh. False when one cannot be read.
bool read_hulls(const Object* holder, const char* property, CollisionSource source, std::vector<LocalHull>* out);
struct HullLists {
    std::vector<Hull> hulls;
    std::vector<Vec3> vectors;
    std::vector<uint16_t> triangles;
    bool add(const LocalHull& hull);  // false: more than the counts can say
};

struct LocalTriangle { Vec3 p[3]; CollisionSource source; uint8_t section = 0, split = 0; };
struct Placement {
    uint32_t first_id, count, local_mesh;
    float matrix[12];
    Vec3 scale;
    uint32_t materials = UINT32_MAX;  // of Cook::materials
    uint32_t spare = 0;
};
// Full-resolution cooked component grid, split into small tiles for world
// broad phase. Two bits per cell (hole and diagonal), and either uint16
// height samples or exact float32 world positions when the fit differs.
constexpr uint16_t kTileCells = 8;
constexpr uint8_t kHole = 1, kFlip = 2;
struct TerrainTile {
    Box box;
    float matrix[12];
    uint32_t offset, group, first_id;
    uint16_t x, y, width, height; // cell count along each axis
    uint32_t world_positions;

    size_t samples() const { return size_t(width + 1) * (height + 1); }
    size_t sample_bytes() const { return samples() * (world_positions ? sizeof(Vec3) : sizeof(uint16_t)); }
    uint32_t cells() const { return uint32_t(width) * height; }
    size_t data_bytes() const { return sample_bytes() + (cells() + 3) / 4; }
    uint8_t flags(const uint8_t* data, uint32_t cell) const {
        return (data[sample_bytes() + cell / 4] >> (2 * (cell % 4))) & 3;
    }
    Vec3 project(uint32_t column, uint32_t row, uint16_t sample) const {
        return transform_collision_point<3>(matrix, {1, 1, 1},
            {float(x + column), float(y + row), float(int32_t(sample) - 32768) * (1.f / 128.f)});
    }
    Vec3 vertex(const uint8_t* data, uint32_t column, uint32_t row) const;
    void corners(const uint8_t* data, uint32_t cell, Vec3 out[4]) const;
};
static_assert(sizeof(TerrainTile) == 96, "ALC3 terrain disk ABI");
constexpr uint8_t kTerrainCorners[2][2][3] = {{{0, 1, 3}, {0, 3, 2}}, {{0, 1, 2}, {2, 1, 3}}};
inline uint8_t terrain_cell_flags(const uint8_t* info, uint32_t width,
                                  uint32_t x, uint32_t y, uint32_t max_tessellation) {
    const uint32_t patch = (y - y % max_tessellation) * width + x - x % max_tessellation;
    return (info[patch] & kHole) | (info[y * width + x] & kFlip);
}
struct TerrainInput {
    bool present = false;
    std::vector<TerrainTile> tiles;
    std::vector<uint8_t> data;
};

struct SolidsInput {
    bool root_outside = false;
    std::vector<BspNode> nodes;
    std::vector<BspLeaf> leaves;
    std::vector<uint16_t> planes;
    std::vector<int32_t> materials;  // references of the level
    uint32_t placements_without_hulls = 0;
};

struct Cook {
    std::vector<std::vector<LocalTriangle>> meshes;
    std::vector<std::vector<LocalHull>> hulls;  // of the mesh with the same index
    SolidsInput solids;
    std::vector<Placement> placements;
    std::vector<std::vector<int32_t>> materials;  // the words of a MeshMaterials each
    TerrainInput terrain;
};

// All resident geometries share one table. The level slot is valid only
// within the current set of trace windows, like the projection pointers.
// Like the trace windows, only the simulation thread may access this cache.
struct SweepMemo {
    struct Key {
        Vec3 start, dir, extent;
        float min_z, best;
        uint32_t best_rank, instance, eligible, mode, level;
    };
    static_assert(sizeof(Key) == 16 * sizeof(uint32_t), "compare exact query bits without padding");
    struct Entry {
        Key key{};
        uint32_t rank = UINT32_MAX;
        float time, depth;
        Vec3 normal;
        int32_t triangle, ordinal;
        CollisionSource source;
    };
    std::array<Entry, 512> slots{};
};
static_assert(sizeof(SweepMemo) <= 56 * 1024, "one sweep table per collision world");

// Only static placements participate. Keep leaf order and use a seven-bit
// mask (ALC3 stores the triangle count in three bits). A dense mesh can
// fall back to its own tree without evicting any of its neighbours.
struct WindowClip {
    struct Leaf { Node node; uint8_t mask; };
    static constexpr size_t capacity = 512, per_mesh = 64;
    enum class State : uint8_t { Pending, Clipped, Traverse };
    struct Slot {
        uint16_t first = 0;
        uint8_t count = 0;
        State state = State::Pending;
    };
    Vec3 center{}, span{};
    std::vector<Leaf> leaves;
    std::vector<Slot> slots;
    void build(Slot& slot, const View& view, const Instance& in);
    static bool touches(Vec3 center, Vec3 span, Vec3 a, Vec3 b, Vec3 c);
};

// Scratch for short movement sweeps in a single LevelCollisionWorld.
// Only immutable cooked placements are keys. Dropping or replacing any
// resident geometry invalidates the entire table before reuse.
struct ProjectionCache {
    WindowClip* clip = nullptr;
    size_t first_instance = 0;
    uint32_t level = 0;
    std::unique_ptr<SweepMemo> sweeps;
    struct Bounds {
        const Instance* instance = nullptr;
        const Box* local = nullptr;
        Box world;
    };
    struct Face {
        const Instance* instance = nullptr;
        const Triangle* local = nullptr;
        Vec3 a, b, c, normal;
        bool reversed;
    };
    std::array<Bounds, 1024> bounds;
    std::array<Face, 512> faces;

    // Drop unused stride bits (128-byte instances, 2-byte aligned
    // triangles). A collision only evicts a slot, both keys are checked.
    static uint32_t hash(const Instance& in, const void* local) {
        return uint32_t(uintptr_t(&in) >> 7) * 0x9e3779b1u +
               uint32_t(uintptr_t(local) >> 1) * 0x85ebca6bu;
    }
    const Box& project(const Instance& in, const Box& box) {
        auto& slot = bounds[hash(in, &box) >> 22];
        if (slot.instance != &in || slot.local != &box)
            slot = {&in, &box, in.project(box)};
        return slot.world;
    }
    const Face& project(const Instance& in, const Triangle& tri, const Vec3* positions, bool reverse);
};

// The arrays of one mesh in their own block. Never written after the loader checked them.
struct SharedMesh {
    Mesh mesh;           // the hash and the three counts name it, its places are those of the first file
    uint64_t sum = 0;    // CacheHash of the bytes
    uint32_t sources = 0, leaves = 0;  // what the check of the arrays found
    size_t size = 0;
    std::unique_ptr<uint8_t[]> bytes;
    std::shared_ptr<std::atomic<size_t>> held;  // of the world that it counts for
    SharedMesh() = default;
    SharedMesh(SharedMesh&&) = default;
    ~SharedMesh() { if (held) *held -= size; }
    void count_in(const std::shared_ptr<std::atomic<size_t>>& total) { if (!held && total) held = total, *held += size; }
    bool named_like(const Mesh& other, uint64_t other_sum, size_t other_size) const {
        return sum == other_sum && size == other_size && !std::memcmp(mesh.hash, other.hash, sizeof mesh.hash) &&
               mesh.vertices == other.vertices && mesh.nodes == other.nodes && mesh.triangles == other.triangles;
    }
};

struct View {
    const Mesh* meshes = nullptr;
    const Part* parts = nullptr;  // one for each mesh
    const Instance* instances = nullptr;
    const Node* tlas = nullptr;
    const uint32_t* order = nullptr;
    const uint8_t* rank = nullptr;
    uint32_t instance_count = 0;
    uint32_t mesh_triangles = 0;
    const TerrainTile* tiles = nullptr;
    const uint8_t* terrain_data = nullptr;
    uint32_t tile_count = 0;
    const SolidCounts* solids = nullptr;  // null: an image without the section
    const BspNode* bsp_nodes = nullptr;
    const BspLeaf* bsp_leaves = nullptr;
    const uint16_t* bsp_planes = nullptr;
    const MeshHulls* mesh_hulls = nullptr;
    const Hull* hulls = nullptr;
    const Vec3* hull_vectors = nullptr;
    const uint16_t* hull_triangles = nullptr;
    const int32_t* materials = nullptr;  // the lists
    Box bsp_box{};                  // around all leaf hulls
    uint32_t bsp_group = kNoGroup;  // of the triangles of the level BSP
};
} // namespace alc3

// The meshes that the resident levels of one collision world hold. It owns none of them: a level holds a counted
// reference to each, and the last one frees the block. Loaders and the game thread may use the same list.
class CollisionMeshList {
public:
    // A mesh of the same name with an owner, or null. The caller becomes an owner in the same step.
    // `after` goes on behind an earlier answer that had other bytes.
    std::shared_ptr<const alc3::SharedMesh> find(const alc3::Mesh& mesh, uint64_t sum, size_t size, size_t& after);
    void add(const std::shared_ptr<const alc3::SharedMesh>& mesh);
    size_t alive() const;
    // Bytes of the meshes that levels of this world own now, each once, whichever level brought it.
    const std::shared_ptr<std::atomic<size_t>>& held() const { return held_; }
private:
    std::shared_ptr<std::atomic<size_t>> held_ = std::make_shared<std::atomic<size_t>>(0);
    mutable std::mutex lock_;
    std::vector<std::weak_ptr<const alc3::SharedMesh>> known_;
    std::vector<uint64_t> sums_;  // of known_
};
// Each level keeps its own copy: ME_OWN_MESHES=1 on the host, own_meshes.flag on the console.
extern bool own_meshes;

class Package;
bool package_has_terrain(const Package&, size_t first = 0, size_t count = SIZE_MAX);
} // namespace amr
