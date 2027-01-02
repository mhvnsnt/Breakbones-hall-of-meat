// Level collision geometry and queries.
//
// The collision world is built from the cooked packages of the loaded levels:
//   - the BSP of each level's UModel (nodes + vertex pool + points),
//   - the UPolys of every BlockingVolume's brush model,
//   - the kDOP triangle tree and LOD0 positions of every placed StaticMesh,
//   - the convex/box/sphere primitives of the StaticMesh BodySetup.
//
// Everything is flattened to world-space triangles (Unreal units, Z up) and
// indexed by a BVH. The query interface follows UE3's LineCheck: a segment with
// an axis-aligned extent (zero extent is a ray) and a point/box overlap test.
//
// The module reads export bytes only through Package::export_reader(); bodies
// must be resident, so load the level packages with Package::Mode::kWhole.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "objects.h"
#include "vm.h"  // Vec3

namespace amr {
class Package;
struct ComponentTimes;
extern bool window_slow;
extern bool mover_tree_slow;
extern bool mover_rows_slow;
// The number of stores into the pose or the collision flag of a mover. 0 outside of a tick
// or while such a field is lent: then each query reads the movers itself. The
// first query of a tick always reads them.
extern uint64_t mover_mark;
extern bool mover_mark_slow;
void note_mover_store(const Object* owner, bool lent);
struct MoverMarkScope {
    MoverMarkScope();
    ~MoverMarkScope() { mover_mark = 0; }
    MoverMarkScope(const MoverMarkScope&) = delete;
    MoverMarkScope& operator=(const MoverMarkScope&) = delete;
};
// A/B control for one mover list per native probe that casts a few rays with
// no script between them: ledges, hands against a wall, a walk to a point.
extern bool probe_batch_slow;
extern bool wide_window_slow;
extern bool box_faces_old;  // a box against the triangles of a mesh as before the function of the PC
extern bool no_moving_hull;  // A/B control: a blocking volume that moves answers a box triangle by triangle, as before
extern bool ray_triangles;  // A/B control: lines meet triangles everywhere, as before, not the hulls and the BSP tree
// Until 9f229c7f every cast of a batch asked the live switches of each actor in its way again.
extern bool batch_groups_slow;
extern bool component_index_slow;

class Linker;
struct PcHullSpace;
struct OctreeThing;
namespace alc3 { struct Cook; struct View; struct Instance; struct ProjectionCache; struct WindowClip; struct MeshMaterials; struct Part; struct SharedMesh; }
class CollisionMeshList;
using CollisionActorFilter = std::function<bool(const Object*)>;

enum class CollisionSource : uint8_t {
    None = 0,
    Bsp,         // level UModel
    Brush,       // BlockingVolume UPolys
    StaticMesh,  // kDOP collision triangles
    Convex,      // StaticMesh BodySetup convex hull
    Box,         // StaticMesh BodySetup box
    Sphere,      // StaticMesh BodySetup sphere
    Synthetic,   // add_triangle()/add_box()
    Terrain,     // cooked TerrainComponent grid
};

// Any is an ordinary trace. Blocking is a pawn move. Clearance asks only
// whether the box would end deeper than the contact skin in something, for a
// move that is allowed to graze what it already touches.
enum class KdopEntry { EntryAxis, AgainstTravel, CloseAxis, Reject };
KdopEntry retail_kdop_entry(float enter, float leave, float exit_dot, bool nearly_parallel);
float retail_trace_time(float raw, float distance, bool accurate, bool kdop);

enum class SweepContact { Any, Blocking, Clearance };

// Tolerances of a blocking sweep, in uu (docs/MOVEMENT.md). They are fixed
// lengths, so a contact behaves the same anywhere inside the UE3 world box
// (+-262144 uu, where one float step is 1/64 uu).
// The deepest a box may sit inside a surface and still be in contact with it.
constexpr float kContactSkin = 1.0f / 16.0f;
// How much deeper one sweep may leave the box in a surface before it blocks.
constexpr float kRideSlack = 1.0f / 256.0f;

const char* collision_source_name(CollisionSource s);

struct CollisionHit {
    bool hit = false;
    // Fraction of start -> end (0..1) at which the swept box centre touches.
    float time = 0.0f;
    // World position of the swept box centre at the hit (the contact point of
    // the box, not of its centre, is location - extent * normal).
    Vec3 location{0, 0, 0};
    // World unit normal of the triangle that limited the move, pointing away
    // from the surface.
    Vec3 normal{0, 0, 0};
    // Owner objects when the geometry came from one (null for synthetic data
    // and for exports the linker did not resolve).
    Object* actor = nullptr;
    Object* component = nullptr;
    CollisionSource source = CollisionSource::None;
    int32_t triangle = -1;  // index in the built triangle list, for debugging
    // Blocking sweeps only: how far inside the contact plane the box starts,
    // when recovery is needed. The slide caps the correction per sweep.
    // Zero for an entry or a contact too shallow to require recovery.
    float depth = 0.0f;
    // Local kDOP triangle in the cooked mesh's collision order, when known.
    int32_t mesh_triangle = -1;
    int32_t place = -1;  // of that triangle in the packed arrays of its level, when known
    // What the cook knows of the materials of the mesh, or of the BSP, and the element that a line met (-1: none, or a box).
    const alc3::MeshMaterials* materials = nullptr;
    int32_t section = -1;
    Object* material_interface = nullptr;
    Object* producer_phys_material = nullptr;
    int32_t item = -1;
    int32_t level_index = -1;
    Name bone_name{};
    bool start_penetrating = false;
    bool component_time = false;  // time and location are those of the PC's component, not the raw contact
};

// Optional eligibility and multi-hit output for script line checks. The
// collector keeps the nearest contact per primitive, or one for world BSP.
struct LineTraceQuery {
    bool (*accept)(const void* context, Object* actor, Object* component, CollisionSource source) = nullptr;
    const void* context = nullptr;
    std::vector<CollisionHit>* hits = nullptr;
    bool complex = false;
    const CollisionActorFilter* filter = nullptr;
    bool retail_move_extent = false;
    bool td_move_extent = false;
    // The caller applies the pull-back to the time (me_trace::component_contact). A box can then meet the level BSP up to
    // one pull-back past its end, with a time from 1 on.
    bool past_end = false;
    // The PC asks the level BSP first and the other things on what is left of the line (0x00c10f70). A part compares the
    // pulled back times of the components (ComponentTimes).
    enum class Part : uint8_t { All, Bsp, Things } part = Part::All;
    // TRACE_StopAtFirstHit (0x200): the first contact that is found, not the nearest. The BSP goes before all things, then
    // the order of the octree counts, and in a mesh the order of its hulls. Only with past_end, and only for a caller that
    // reads the contact: yes or no is the same.
    bool first_found = false;
    bool material = false;       // fill `materials` and `section` of the contacts
    bool bsp_material = false;   // TRACE_Material (0x800): also for the level BSP
    bool retail_kdop = false;
    // TdMove extent checks use simple collision even with two-sided hits.
    bool simple_box = false;
    bool simple_line = false;
    // Nonzero only within one read-only group of character sweeps against
    // this world. Moving instance transforms cannot change inside the group.
    uint64_t sweep_batch = 0;
    // The issuing walking step also guarantees no mover enable/disable
    // or transform changes until it issues a new batch.
    bool nearby_movers = false;
    // Names the rules of `accept` and `filter`, nonzero when they depend only on this number and on what stays
    // the same for the whole batch. trace_group_enabled then answers once per actor and batch.
    uint32_t rules = 0;
    // The body that asks, for a line that stands for it. A volume then stops it by BlockRigidBody and the channels of the two
    // (0x00d4dd80), whatever it does to lines. Only a volume.
    const Object* body = nullptr;
    static constexpr uint32_t kMoveRules = 1u << 31, kPawnRules = 1u << 30, kBodyRules = 1u << 29;  // with trace flags below
    bool accepts(Object* actor, Object* component, CollisionSource source) const {
        return (!filter || (*filter)(actor)) && (!accept || accept(context, actor, component, source));
    }
    void collect(const CollisionHit& hit) const;
};

struct CollisionStats {
    size_t levels = 0;
    size_t bsp_models = 0;
    size_t bsp_triangles = 0;
    size_t brush_models = 0;
    size_t brush_triangles = 0;
    size_t mesh_instances = 0;
    size_t mesh_triangles = 0;
    size_t convex_hulls = 0;
    size_t convex_triangles = 0;
    size_t boxes = 0;
    size_t box_triangles = 0;
    size_t spheres = 0;
    size_t sphere_triangles = 0;
    size_t sphyls = 0;
    size_t missing_meshes = 0;   // placed components whose mesh was not resident
    size_t bad_exports = 0;      // bodies the parsers could not walk
    size_t triangles = 0;        // total queryable triangles, including implicit terrain
    size_t vertices = 0;         // unique world-space positions
    size_t groups = 0;           // actor/component/source/flags runs
    size_t bvh_nodes = 0;
    size_t bvh_leaves = 0;
    size_t bytes = 0;            // vertex + triangle + order + BVH + group storage. A level without its shared meshes, a world with them
    // The same total split by structure, for the host report.
    size_t vertex_bytes = 0;
    size_t triangle_bytes = 0;
    size_t order_bytes = 0;
    size_t bvh_bytes = 0;
    size_t group_bytes = 0;
    size_t terrain_bytes = 0;
    size_t terrain_triangles = 0;
};

// Where the cooked container's load time goes. A console run prints one line per
// phase; the fields are wall time inside that section of load_cooked, so `read`
// includes the container hash it computes on the way in.
struct CollisionDecodeCost {
    uint64_t open_us = 0;       // fopen, header, version and length checks
    uint64_t io_us = 0;         // card reads of the key, block table and stored blocks
    uint64_t hash_us = 0;       // the container hash, computed on the way in
    uint64_t alloc_us = 0;      // the four final arrays' allocation
    uint64_t decode_us = 0;     // LZ4 block decode into the scratch image
    uint64_t deplane_us = 0;    // byte-plane image to record order
    uint64_t groups_us = 0;     // group rows: object reference fix-up
    uint64_t verify_us = 0;     // payload hash, triangle/order/BVH validation
    uint64_t adopt_us = 0;      // bounds, stats and the BVH's metadata
    uint64_t identity_us = 0;   // the key/identity check that runs before the decode
    uint64_t build_us = 0;      // the package build, when the cache misses
    uint64_t read_bytes = 0;    // stored bytes read from the card
    uint64_t raw_bytes = 0;     // decoded bytes
    uint64_t deplane_bytes = 0; // bytes written through the de-plane scratch
};

// Scenario-wide, fixed before building or starting asynchronous loaders.
// Selects the cooked mesh and movable brush policy for host scenarios.
void set_cooked_collision_flags(bool enabled);
bool cooked_collision_flags();

class CollisionGeometry {
public:
    CollisionGeometry();
    ~CollisionGeometry();
    CollisionGeometry(const CollisionGeometry&) = delete;
    CollisionGeometry& operator=(const CollisionGeometry&) = delete;

    // Builds the collision world for the named level packages. The linker must
    // have linked the packages and instantiate_all() must have run so level
    // actors and their properties exist. Level packages must be loaded with
    // Package::Mode::kWhole so the cooked native tails (BSP, kDOP, UPolys) are
    // available. Returns false and fills *error only when no level is usable;
    // individual exports that fail to parse are counted in stats().bad_exports.
    bool build(Linker& lk, const std::vector<std::string>& level_packages, std::string* error);

    // ACC1: pointer-free little-endian final arrays; no finalize on load.
    bool save_cooked(const std::string& path, Linker& lk, const std::vector<uint8_t>& key,
                     std::string* error) const;
    bool load_cooked(const std::string& path, Linker& lk, const std::vector<uint8_t>& key,
                     std::string* error, CollisionDecodeCost* cost = nullptr);
    // Compares all array bytes and every relocated group/metadata field.
    bool byte_identical(const CollisionGeometry& other, std::string* error) const;

    bool build_level(Linker& lk, const std::string& level, std::string* error);
    // Query-only brush hulls. Never add this index to blocking world sweeps.
    bool build_me_volumes(Linker& lk, const std::string& level, std::string* error);

    bool cook_level_instanced(const std::string& path, Linker& lk, const std::string& level,
                              const std::vector<uint8_t>& key,
                              const std::vector<std::string>& sources, std::string* error);
    bool save_level_instanced(const std::string& path, Linker& lk,
                              const std::vector<uint8_t>& key,
                              const std::vector<std::string>& sources, std::string* error,
                              const alc3::Cook* cook = nullptr) const;
    bool is_instanced() const { return bool(instanced_); }
    // For the order of the octree (octree_order.h): how many placements touch a cell, and what the octree knows of one.
    size_t count_touching(const Vec3& lo, const Vec3& hi, size_t enough) const;
    bool octree_thing(const Object* component, OctreeThing* out) const;
    // Every component, and one that the level does not know, by the index and by a scan of all placements: how many
    // were asked, 0 when one differs. `also`: more to ask, such as those that left. Tests only.
    size_t check_components(const std::vector<const Object*>& also = {}) const;
    std::vector<const Object*> components() const;
    void read_actor_order(const Linker& lk);
    // Can a check inside this box reach the level BSP at all.
    bool near_tree(const Vec3& lo, const Vec3& hi) const;
    // Every check of Mirror's Edge asks the hulls and the BSP tree. Triangles alone answer in another way, so a level that
    // brings nothing else must not start. The error names it.
    bool require_solids(const std::string& level, std::string* error) const;
    bool has_solids() const;  // the cook carries the level BSP and the hulls as the PC asks them
    bool has_terrain_section() const;
    static size_t native_group_size();
    void bind_moving_brushes(Linker& lk, const std::string& level);
    void bind_moving_brushes(Linker& lk, const std::vector<std::string>& levels);
    // The volumes of one level that move, already found. Their polygons are read here, so before the package lets its bytes go.
    bool bind_moving_brushes(Linker& lk, std::vector<Object*> actors, std::string* error = nullptr);
    bool instanced_corner_hash(uint64_t& stored, uint64_t& computed,
                               bool& contains_corners, std::string* error) const;

    // ALC1 v1: one immutable allocation, portable package-name relocation.
    bool save_level_cooked(const std::string& path, Linker& lk,
                           const std::vector<uint8_t>& key,
                           const std::vector<std::string>& sources, std::string* error) const;
    bool load_level_cooked(const std::string& path, Linker& lk,
                           const std::vector<uint8_t>& key,
                           const std::vector<std::string>& sources, std::string* error, unsigned format = 1,
                           CollisionMeshList* known = nullptr);
    // Loader-owned read/validation. No Linker, names, properties or world access.
    struct LevelPrepareCost {
        uint64_t read_allocate_us=0, integrity_us=0, validate_us=0;
        uint64_t image_alloc_us=0, image_read_us=0, image_bytes=0, image_reads=0;
    };
    bool prepare_level_cooked(const std::string& path, const std::vector<uint8_t>& key,
                              std::string* error, LevelPrepareCost* cost = nullptr,
                              std::unique_ptr<uint8_t[]> image = {}, size_t image_bytes = 0, size_t image_capacity = 0, unsigned format = 1,
                              CollisionMeshList* known = nullptr, std::vector<uint8_t>* found_key = nullptr);
    // Game-owner relocation after private validation; geometry stays unpublished.
    struct BindCursor {
        std::vector<const Package*> packages;
        size_t group = 0;
        uint32_t instance = 0;
        bool done = false;
    };
    bool bind_level_cooked(Linker& lk, const std::vector<std::string>& sources,
                           std::string* error, BindCursor* cursor = nullptr, uint64_t deadline = 0);
    // One place where a marked actor has geometry: a box that stands still, a mover, or a place without a known box.
    struct MarkedGeometry {
        enum Kind : uint8_t { Still, Mover, Anywhere } kind;
        uint8_t marks;
        uint32_t mover;
        Vec3 lo, hi;
    };
    void marked_geometry(uint8_t (*marks)(const Object*), std::vector<MarkedGeometry>& out) const;
    bool line_near(const MarkedGeometry& at, const Vec3& start, const Vec3& end) const;
    const std::vector<std::shared_ptr<const alc3::SharedMesh>>& shared_meshes() const { return shared_meshes_; }
    const void* resident_block() const { return level_block_.get(); }
    bool same_triangles(const CollisionGeometry& other, std::string* error) const;

    const CollisionStats& stats() const { return stats_; }
    const std::vector<std::string>& notes() const { return notes_; }

    // UE3-style line check. `extent` is the half-size of an axis-aligned box:
    // zero is a ray, non-zero sweeps that box from start to end. `time` in the
    // result is the fraction of the segment. Components whose
    // BlockZeroExtent/BlockNonZeroExtent flag excludes the query are skipped.
    // Global queries also require live component CollideActors and owner
    // bCollideActors. An explicit only_component query bypasses that world
    // eligibility, like Actor.TraceComponent's direct component line check.
    // `only_component` limits the hit to that component's triangles (the
    // Actor.TraceComponent filter); null traces every component.
    // `min_normal_z` skips triangles whose unit normal Z is below it, which is
    // the floor query's walkable-surface filter (no wall can steal a t=0 hit).
    // `cull_backfaces` skips triangles whose normal points along the segment
    // (a surface the sweep moves away from); the pawn sweeps use it so a
    // t=0 touch of a surface behind the move cannot pin the box.
    // Blocking sweeps apply the pawn contact policy of docs/MOVEMENT.md. Pawn
    // movement supplies the unrounded requested delta for traversal, contact
    // classification, time of impact and hit position.
    CollisionHit line_trace(const Vec3& start, const Vec3& end,
                            const Vec3& extent = Vec3{0, 0, 0},
                            const Object* only_component = nullptr,
                            float min_normal_z = -2.0f,
                            bool cull_backfaces = false,
                            SweepContact contact = SweepContact::Any,
                            const Vec3* requested_delta = nullptr,
                            const LineTraceQuery* query = nullptr) const;

    // True when an axis-aligned box centred at `location` with half-size
    // `extent` overlaps a triangle that blocks that query. When `out` is
    // non-null it receives the overlapping triangle (time is 0).
    bool point_check(const Vec3& location, const Vec3& extent,
                     CollisionHit* out = nullptr, bool complex = false,
                     const CollisionActorFilter* filter = nullptr) const;
    // One mover alone, in the place its actor has now: its box, and a point_check against nothing else.
    bool component_box(const Object* component, Vec3* low, Vec3* high) const;
    bool overlaps_component(const Object* component, const Vec3& location, const Vec3& extent) const;

    // The hulls and brushes that stop this query and whose instance meets the box lo..hi, in world space. For checks: a
    // mover has the place that the last sweep gave it.
    struct WorldHull {
        const Object* actor;
        const Object* component;
        std::vector<std::array<Vec3, 3>> triangles;
    };
    void each_hull(const Vec3& lo, const Vec3& hi, const LineTraceQuery* query,
                   const std::function<void(const WorldHull&)>& visit) const;

    // The faces that a decal can lie on, in world space, with the normal that points out of the surface: the triangles of one
    // mesh that meet a box, or the polygon of the level BSP that a short line meets. False: nothing of the kind here.
    using FaceVisit = std::function<void(const Vec3 (&corner)[3], const Vec3& normal)>;
    bool mesh_faces(const Object* component, const Vec3& lo, const Vec3& hi, const FaceVisit& visit) const;
    bool bsp_faces(const Vec3& from, const Vec3& to, const FaceVisit& visit) const;

    // Synthetic geometry for tests and tools. finalize() must be called after
    // the last add_* and before a query; build() calls it itself.
    void clear();
    void remove_objects(const ObjectSet& removed);
    bool append_level(Linker& lk, const std::string& level, std::string* error);
    bool replace_static_mesh(Linker& lk, Object* component);
    // A mover of the cooked level gets the placement of the mesh that its component holds now. A mesh without collision
    // leaves it with none. False when the cook does not know the mesh of a mover that is here: it keeps what it had.
    bool wear_mesh(Object* component);
    void add_triangle(const Vec3& a, const Vec3& b, const Vec3& c, Object* actor = nullptr,
                      Object* component = nullptr, CollisionSource source = CollisionSource::Synthetic,
                      bool blocks_ray = true, bool blocks_box = true, uint8_t complex_mask = 0);
    // Axis-aligned box, 12 triangles.
    void add_box(const Vec3& center, const Vec3& half_extents, Object* actor = nullptr,
                 Object* component = nullptr, CollisionSource source = CollisionSource::Synthetic,
                 bool blocks_ray = true, bool blocks_box = true);
    void finalize();

    // Writes every triangle to a Wavefront OBJ (world units, Z up). `path` is
    // opened with fopen; returns false on a write error.
    bool write_obj(const std::string& path) const;

    // Total triangle count (finalize() is implied by build()).
    size_t triangle_count() const { return level_block_ ? stats_.triangles : triangles_.size(); }

    // The three world-space corners of stored triangle `index`, for diagnostics
    // (the movement trace prints the face a stop came from).
    bool triangle_vertices(size_t index, Vec3 out[3]) const;

    // World-space bounds of every stored triangle (empty when there are none).
    Vec3 bounds_min() const { return bmin_; }
    Vec3 bounds_max() const { return bmax_; }
    bool contains(const Vec3& p, float margin) const;

private:
    void bind_moving_brushes(Linker& lk, const std::string* levels, size_t level_count);

    // Triangles store indices into the shared world-space vertex pool. The
    // unit normal, the triangle bounds and the world bounds are recomputed from
    // those positions with the same expressions the old per-triangle copy used,
    // so every query result is bit-identical; only the storage shrinks.
    struct MovingBrush;
    std::vector<std::unique_ptr<MovingBrush>> moving_brushes_;
    std::vector<std::pair<Object*, std::unique_ptr<CollisionGeometry>>> replacement_meshes_;
    struct InstancedMover;
    std::vector<InstancedMover> instanced_movers_;
    // What a scan reads of each mover, in the same order and without gaps.
    struct MoverRow;
    struct MoverRest;
    mutable std::vector<MoverRow> mover_rows_;
    mutable std::vector<std::unique_ptr<MoverRest>> mover_rests_;
    mutable std::vector<uint64_t> mover_batches_;  // the sweep batch that last checked each pose
    bool mover_marks_ = true;  // each component belongs to its mover, so the marks hear of it
    void capture_mover(const InstancedMover& mover) const;
    std::vector<uint8_t> instanced_mover_mask_;
    // The placements of the movers that Kismet can give another mesh: 0 is the one of the package, the others are the spare
    // ones by number. `instanced_movers_` has the one that the mover wears, and the mask covers all of them.
    // `own` of number 0: the mesh of the package, when the mover wore it as its collision came in.
    struct SpareMover { Object* component; uint32_t number, index; const Object* own = nullptr; };
    std::vector<SpareMover> spare_movers_;
    std::unordered_map<const Object*, std::vector<Object*>> mesh_choices_;  // of the actors of these
    bool add_mover(uint32_t index, size_t at);
    void drop_mover(size_t at);
    std::vector<uint16_t> actor_order_;  // of each placement: the place of its actor in ULevel::Actors
    struct ComponentPlace {
        const Object* component;
        uint32_t instance;
    };
    std::vector<ComponentPlace> component_places_;  // by address
    void index_components();
    void forget_components(const ObjectSet& removed);
    uint32_t component_instance(const Object* component) const;  // UINT32_MAX: none
    uint32_t scan_component(const Object* component, uint32_t from = 0) const;
    struct NearMover;
    struct MoverWindow {
        uint64_t batch = 0;
        Vec3 lo{}, hi{};
        std::vector<NearMover> movers;
        bool busy = false;
    };
    mutable MoverWindow mover_window_;
    // The movers that collide and where they are, as of one mover_mark.
    struct MoverList {
        uint64_t mark = 0;
        std::vector<NearMover> movers;
    };
    mutable MoverList mover_list_;
    void read_movers() const;
    void check_mover_list() const;
    mutable uint32_t mover_pose_ = 0;

    struct Triangle {
        uint32_t v[3];   // indices into vertices_
        uint32_t group;  // index into groups_
    };
    // Cache the reflected offset and bit together so native groups still
    // fit the reservation in existing collision bundles.
    struct BoundFlag {
        uint32_t binding = UINT32_MAX;
        void bind(const Property* property);
        bool read(const Object* object, bool fallback) const;
    };
    // One run of triangles that share owner objects and flags (a BSP model, a
    // brush volume, one placed StaticMesh instance, ...). Groups replace the
    // two pointers and two bytes the old Triangle carried.
    struct Group {
        Object* actor = nullptr;
        Object* component = nullptr;
        // Metadata is immutable after linking; flag values remain live.
        Property* actor_collision = nullptr;
        Property* component_collision = nullptr;
        Property* actor_deleted = nullptr;
        BoundFlag actor_block;
        BoundFlag component_block;
        BoundFlag block_ray;
        BoundFlag block_box;
        uint8_t source = 0;  // CollisionSource
        // Low two bits are ray/box eligibility. Marked mesh groups also
        // store the forced-complex eligibility in bits 2 and 3.
        static constexpr uint8_t Ray = 1;
        static constexpr uint8_t Box = 2;
        static constexpr uint8_t KdopRay = 4;
        static constexpr uint8_t KdopBox = 8;
        static constexpr uint8_t MeshPolicy = 16;
        // A mesh of the PC without UseSimpleLineCollision, or without UseSimpleBoxCollision: its triangles answer, not its
        // body (0x00dbaf6d). A marked group has this in the bits above.
        static constexpr uint8_t RayFaces = 32;
        static constexpr uint8_t BoxFaces = 64;
        static bool valid_policy(uint8_t bits) {
            return bits < 128 && !(bits & ((bits & MeshPolicy) ? RayFaces | BoxFaces : KdopRay | KdopBox));
        }
        uint8_t blocks = 0;
        bool replaced_brush = false;  // Live overlay supersedes an older cached pose.

        bool admits(bool ray, bool complex) const {
            if (complex && (blocks & MeshPolicy))
                return (blocks & (ray ? KdopRay : KdopBox)) != 0;
            return (blocks & (ray ? Ray : Box)) != 0;
        }
        bool by_faces(bool ray) const { return (blocks & (ray ? RayFaces : BoxFaces)) != 0; }
        // Whether a check that is not complex passes this shape of a PC mesh, because the mesh answers with its other one.
        bool unused_shape(bool ray) const;
    };
    // 32 bytes. Leaf: `start` is the first order entry, `count` the number of
    // triangles (non-zero). Internal: `count` is 0, `start` is the right child
    // and the left child is the next node (children are built depth first).
    struct BvhNode {
        Vec3 bmin, bmax;
        uint32_t start = 0, count = 0;
    };

    bool build_geometry(Linker& lk, const std::vector<std::string>& levels,
                        std::string* error, bool finish_bvh, bool stable = false,
                        alc3::Cook* cook = nullptr, Object* only_mesh_component = nullptr);
    bool has_mesh_replacement(const Object* component) const;
    std::vector<uint8_t> level_image_header(const char* magic, uint32_t version,
                                             const std::vector<uint8_t>& key) const;
    bool write_level_image(std::vector<uint8_t>& image, const std::string& path, Linker& lk,
                           const std::vector<std::string>& sources, std::string* error,
                           const std::vector<uint8_t>* shared = nullptr) const;
    // Hands over the next bytes of the image that is being read.
    using ImageRead = std::function<bool(void*, size_t)>;
    bool prepare_instanced_arrays(std::string* error, const ImageRead& read, size_t shared_bytes, CollisionMeshList* known);
    bool bind_instanced_movers(uint32_t& index, uint64_t deadline);
    void wear_present_meshes(Linker& lk);
    const InstancedMover* instanced_mover(uint32_t index) const;
    const alc3::Instance& live_instance(const InstancedMover& mover) const;
    bool cook_terrain(Linker&, const std::string&, alc3::Cook&, std::string*);
    bool prepare_terrain(size_t offset, std::string* error);
    friend class LevelCollisionWorld;
    // A conservative list of cooked instances only. Live geometry and
    // eligibility still have to be evaluated on every sweep.
    bool nearby_instances(const Vec3& center, const Vec3& span, uint32_t* indices,
                          size_t capacity, size_t& count, bool& visit) const;
    CollisionHit trace_level(const Vec3& start, const Vec3& end, const Vec3& extent,
                             const Object* only, float min_z, bool cull, SweepContact contact,
                             const Vec3* requested_delta, const LineTraceQuery* query,
                             const uint32_t* candidates, size_t count,
                             alc3::ProjectionCache* projections = nullptr,
                             const ComponentTimes* times = nullptr) const;
    CollisionHit query_instanced(const Vec3& start, const Vec3& dir, const Vec3& extent,
                                 const Object* only, float min_z, bool cull, bool point,
                                 bool any, SweepContact contact = SweepContact::Any,
                                 const Vec3* requested_delta = nullptr,
                                 const LineTraceQuery* query = nullptr,
                                 const uint32_t* candidates = nullptr, size_t count = 0,
                                 alc3::ProjectionCache* projections = nullptr,
                                 uint32_t* blocking_instance = nullptr,
                                 const ComponentTimes* times = nullptr) const;
    bool instanced_triangle(size_t index, Vec3 out[3], uint32_t* group = nullptr) const;
    size_t level_relocations_ = 0;
    std::unique_ptr<alc3::View> instanced_;
    std::vector<alc3::Part> mesh_parts_;
    std::vector<std::shared_ptr<const alc3::SharedMesh>> shared_meshes_;  // this level is one of their owners
    void clear_sweep_cache();
    struct SweepCache;
    mutable std::unique_ptr<SweepCache> sweep_cache_;
    struct HullSpaces;  // of the fixed things that a pawn came near
    struct FaceTrees;   // of the last meshes whose answer hung on the order of the PC
    PcHullSpace hull_space(const alc3::Instance& in, const Group& group) const;
    int32_t node_triangle(int32_t node, const Vec3& place, int32_t* of = nullptr) const;
    // Names the materials of a contact that this geometry found.
    void name_materials(CollisionHit& hit, bool ray) const;
    // Where the triangles of the BSP nodes lie in the view, by id from bsp_first_ on. Made by the first line that needs it.
    bool bsp_triangle(uint32_t id, Vec3 out[3]) const;
    mutable std::vector<uint32_t> bsp_places_;
    mutable uint32_t bsp_first_ = 0;
    mutable std::unique_ptr<HullSpaces> hull_spaces_;
    mutable std::unique_ptr<FaceTrees> face_trees_;
    uint32_t vertex_index(const Vec3& p);
    uint32_t group_index(Object* actor, Object* component, CollisionSource source,
                         uint8_t blocks);
    static void bind_group_properties(Group& group);
    void refit_bounds();
    bool group_enabled(const Group& g, bool ray) const;
    bool trace_group_enabled(const Group& g, uint8_t extent_mask, const Object* only,
                             const LineTraceQuery* query) const;
    Vec3 triangle_normal(const Triangle& t) const;
    Vec3 triangle_min(const Triangle& t) const;
    Vec3 triangle_max(const Triangle& t) const;

    void add_transformed(const Vec3& a, const Vec3& b, const Vec3& c, const float* m,
                         const Vec3& scale, Object* actor, Object* component,
                         CollisionSource source, bool blocks_ray, bool blocks_box,
                         uint8_t complex_mask = 0);
    uint32_t build_node(uint32_t start, uint32_t count, const std::vector<Vec3>& centroids);
    bool trace_node(uint32_t node, const Vec3& start, const Vec3& dir,
                    const struct SlabDirection& slabs, const Vec3& extent,
                    float max_time, float* best, CollisionHit* hit,
                    const Object* only_component, float min_normal_z,
                    bool cull_backfaces, SweepContact contact,
                    const Vec3* requested_delta, const LineTraceQuery* query) const;
    bool point_node(uint32_t node, const Vec3& center, const Vec3& extent, CollisionHit* out, bool complex,
                    const CollisionActorFilter* filter) const;

    const Vec3* vertex_data() const { return level_block_ ? level_vertices_ : vertices_.data(); }
    const Triangle* triangle_data() const { return level_block_ ? level_triangles_ : triangles_.data(); }
    const uint32_t* order_data() const { return level_block_ ? level_order_ : order_.data(); }
    const BvhNode* node_data() const { return level_block_ ? level_nodes_ : nodes_.data(); }
    const Group* group_data() const { return level_block_ ? level_groups_ : groups_.data(); }
    // Disk image plus aligned native group rows; never contains disk pointers.
    std::unique_ptr<uint8_t[]> level_block_;
    const Vec3* level_vertices_ = nullptr;
    const Triangle* level_triangles_ = nullptr;
    const uint32_t* level_order_ = nullptr;
    const BvhNode* level_nodes_ = nullptr;
    Group* level_groups_ = nullptr;
    std::vector<Vec3> vertices_;
    std::vector<Triangle> triangles_;
    std::vector<uint8_t> sections_;  // of the triangles, up to the last that belongs to a mesh
    std::unordered_map<const Object*, std::vector<int32_t>> materials_;  // by component: the words of a MeshMaterials
    std::vector<Group> groups_;
    Vec3 bmin_{0, 0, 0};
    Vec3 bmax_{0, 0, 0};
    std::vector<uint32_t> order_;
    std::vector<BvhNode> nodes_;
    // Build-time only: open-addressed exact-duplicate vertex index, released in
    // finalize() once every triangle has its three pool indices.
    std::vector<uint32_t> vertex_table_;
    size_t vertex_count_ = 0;
    CollisionStats stats_;
    std::vector<std::string> notes_;
};

// Helpers shared by the host tool and tests: the UE3 rotator -> basis matrix
// used for actor transforms (pitch, yaw, roll in 65536 units per turn).
void collision_rot_axes(int32_t pitch, int32_t yaw, int32_t roll, float x[3], float y[3],
                        float z[3]);

// Actor transform used for placed components (DrawScale * DrawScale3D *
// rotation, pivot-adjusted translation in matrix[12..14]). `scale` receives the DrawScale
// product; both are identity when the actor is null. Returns false only for a
// null actor, in which case the outputs are identity.
// Use the unshifted actor frame only for vertices baked with their pivot.
bool collision_actor_transform(Object* actor, float matrix[16], float scale[3], bool use_pivot = true);
// Parent portion of UE3's primitive transform, including PrePivot and the
// component's inheritance flags. Compose the component's local transform next.
void collision_component_parent_transform(Object* owner, Object* component, float matrix[16], float scale[3]);

// Local-space origin and extent from the cooked UStaticMesh FBoxSphereBounds.
bool collision_static_mesh_bounds(Object* mesh, Vec3& center, Vec3& extent);
// Gameplay queries use only the bounds prepared during actor admission or a mesh swap.
bool cached_static_mesh_bounds(const Object* mesh, Vec3& center, Vec3& extent);
void prepare_breakable_mesh_bounds(Object* actor);
// Populate the placed puzzle board's cooked-script-facing mesh bounds while
// the package's native mesh header is still available.
bool has_native_collision_inputs(const Object* object);
void prepare_puzzle_board_bounds(Object* actor);

// Cooked FMatrix array of a StaticMeshCollectionActor: one row-major 4x4 per
// component, translation in M[12..14], after the tagged body. Appends 16
// floats per matrix to `matrices` and returns the matrix count (0 when the
// export has no cooked tail or no components). Level packages must be whole.
size_t collision_collection_matrices(Object* collection_actor, std::vector<float>* matrices);

// Factor the ordinary collection transform as component vertex scale followed
// by this matrix. The input is the saved ParentToWorld, not an actor pose.
void collision_compose_collection_transform(Object* component, float matrix[16], Vec3* scale);

// Cooked ATerrain alpha maps: the native tail ATerrain::Serialize writes after
// Heights and InfoData — an array of byte grids, each NumVerticesX *
// NumVerticesY bytes in row-major order (Data(Y * NumVerticesX + X)). Used by
// Engine.Terrain.GetLayerAlpha. Returns false when the object is not a cooked
// Terrain export with a readable tail; `out` is cleared either way.
struct TerrainAlphaMaps {
    int32_t num_vertices_x = 0;
    int32_t num_vertices_y = 0;
    std::vector<std::vector<uint8_t>> maps;
};
const TerrainAlphaMaps* terrain_alpha_maps(const Object* terrain);
// Cooked retention selects individual breakable stage meshes.
Object* static_mesh_first_material(Linker& linker, Object* mesh);
void prepare_retained_collision_mesh(Linker& linker, Object* mesh);
// Shared enumerator for the offline cook and the manifest-absent fallback.
void visit_breakable_collision_meshes(Object* actor, const std::function<void(Object*)>& visit);
void prepare_breakable_collision_assets(Linker& linker, Object* actor);
struct CollisionNativeAssetMemory {
    size_t terrain_bytes = 0;
    size_t breakable_mesh_bytes = 0;
};
CollisionNativeAssetMemory collision_native_asset_memory(const Linker& linker);
CollisionNativeAssetMemory collision_native_asset_memory(const Package& package);

}  // namespace amr
