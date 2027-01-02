#pragma once
#include "movement.h"
#include "collision_instanced.h"
#include <memory>
#include <functional>
#include <map>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include "cache_hash.h"
#include "file_version.h"
#include "async_level_loader.h"
namespace amr {
// Per-level immutable collision. The order of resident entries is activation order.
// Equal-time contacts retain the first local BVH hit, then the first resident level.
// This differs from legacy global median-tree traversal on ambiguous contacts.
struct LevelCollisionIdentity {
    struct Cost {
        uint64_t package_files=0, package_bytes=0, package_hits=0, package_io_us=0, package_sha_us=0;
        uint64_t pipeline_bytes=0, pipeline_overlap_us=0;
        uint64_t config_files=0, config_bytes=0, config_io_us=0, config_sha_us=0;
        uint64_t sample_bytes=0, sample_hits=0;
        uint64_t receipt_hits=0, traversal_us=0, key_us=0;
        uint64_t graph_objects=0, graph_classes=0;
        uint64_t source_rows=0;  // imports and exports read to tell the levels from the other packages
    } cost;
    std::vector<uint8_t> key;
    std::vector<std::string> sources;
    std::string digest;
};
struct LevelCollisionWalk;
// Exact file SHA-256, remembered only for the same filesystem version.
// The optional receipt is local to a verified installation, never a portable manifest.
class LevelCollisionSourceHashes {
public:
    using Version = FileVersion;
    // On a successful yield, walk->reading stays set and size and digest are untouched.
    bool hash(const std::string&, uint64_t*, Sha256Digest*, LevelCollisionIdentity::Cost&, bool config,
              bool allow_pipeline = false, LevelCollisionWalk* walk = nullptr, uint64_t deadline = 0);
    bool open_receipt(const std::string& path, const std::string& pack);
    void save_receipt() const;
    // ME runtime only. The optional portable index maps sampled fingerprints
    // to the original, fully hashed cook inputs. Strict skips both disk caches.
    void open_me_sources(const std::string& directory, const std::string& pack);
    // An empty diagnostic means every installed zone has a valid sample index.
    std::string open_me_zones(const std::vector<std::string>& directories, const std::string& pack);
    bool open_samples(const std::string& path, std::string* revision = nullptr);
    void remember_sample(const std::string& path, const Version& version, const std::string& sample);
    static bool append_sample(const std::string& index, const std::string& path,
                              const Sha256Digest& full);
private:
    struct Entry { Version version; Sha256Digest digest; bool receipt; bool sampled = false; };
    std::map<std::string, Entry> entries_;
    std::string receipt_path_, pack_;
    std::map<std::string, Sha256Digest> samples_;
    mutable bool dirty_ = false;
};
// Disambiguate staged variants without allocating a second collision image.
// The selected file must still pass load_level_cooked's complete validation.
bool alc3_matches_key(const std::string& path, const std::vector<uint8_t>& key);

// A validated disk image with no pointers into a live world. Only a fresh
// identity from the admitted package can authorize binding its object indices.
struct PrivateCollision {
    std::vector<uint8_t> key;
    std::unique_ptr<CollisionGeometry> geometry;
    std::unique_ptr<PrivateCollision> volumes;
    std::string path, sample;
    std::shared_ptr<CollisionMeshList> known;  // of the world that will take it
    FileVersion version{};
    void sample_source(const Package& package);
    bool bound = false;
    bool prepare(const std::string& file, size_t& budget);
    std::unique_ptr<CollisionGeometry> bind(Linker& lk, const LevelCollisionIdentity& id);
};

// Optional exact field roots for a campaign exchange. Geometry references
// reached from the target remain mandatory even outside this view.
using LevelCollisionProviders = std::vector<std::string>;
// One walk belongs to one admitted package. Call again with the same
// inputs after a yield. A zero deadline drains it, including on restore.
struct LevelCollisionWalk {
    struct Props {
        std::array<Property*, 4> refs{};
        Property* array = nullptr;
    };
    enum Phase { Start, Graph, Terrain, Sources, Inputs, Done } phase = Start;
    std::set<std::string> sources;
    std::unordered_map<const Class*, Props> properties;
    std::unordered_set<const Package*> visited_packages;
    std::unordered_set<Object*> visited;
    std::vector<Object*> pending;
    const std::vector<Object*>* exports = nullptr;
    const Package* target = nullptr;
    size_t cursor = 0;
    bool wide_indices = false;
    // Named story images compare the complete key and never use a digest as a file name.
    bool key_only = false;
    // The full-file fallback can span frames. Only a finished source
    // enters the shared cache. Dropping this walk releases its open file.
    struct SourceRead;
    std::shared_ptr<SourceRead> reading;
};
bool level_collision_identity(Linker& lk, const std::string& level,
                              const std::string& coalesced, LevelCollisionIdentity* out,
                              std::string* error, LevelCollisionSourceHashes* hashes = nullptr, unsigned format = 1,
                              bool hash_pipeline = false, const LevelCollisionProviders* providers = nullptr,
                              LevelCollisionWalk* walk = nullptr, uint64_t deadline = 0);
class LevelCollisionWorld final : public CollisionWorld {
public:
    std::string cache_dir, cook_dir, coalesced;
    // The meshes of its levels. A loader takes a reference to the list with its request.
    const std::shared_ptr<CollisionMeshList> meshes = std::make_shared<CollisionMeshList>();
    bool cache_disabled = false;
    bool verify_corners = false;
    bool require_async = false;
    bool hash_pipeline = false;
    unsigned format = 1;
    std::unique_ptr<AsyncLevelLoader> async_loader;
    std::function<void(const std::string&)> log;
    bool open_identity_receipt(const std::string& path, const std::string& pack) {
        return source_hashes_.open_receipt(path, pack);
    }
    void save_identity_receipt() const { source_hashes_.save_receipt(); }
    // Adopt an already prepared private level; never rewrites resident arrays.
    bool adopt(const std::string&, std::unique_ptr<CollisionGeometry>);
    bool add(Linker& lk, const std::string& level, std::string* error,
             const std::string* next_startup_level = nullptr);
    bool replace_static_mesh(Linker& lk, Object* component);
    bool wear_mesh(Object* component) override;
    void drop(const std::string& level);
    void forget_objects(const ObjectSet& removed);
    bool component_sweeps() const override;
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*,
                        const Vec3* requested_delta = nullptr,
                        const LineTraceQuery* query = nullptr) override;
    bool line_trace(const Vec3&, const Vec3&, const Vec3&, SweepHit*, const Object* = nullptr,
                    float = -2.f, bool = false, SweepContact = SweepContact::Any,
                    const LineTraceQuery* = nullptr) override;
    bool ray_blocked(const Vec3&, const Vec3&, const LineTraceQuery*, const Object*, RayPurpose,
                     const Object* target = nullptr) override;
    CollisionHit trace(const Vec3&, const Vec3&, const Vec3& = {}, const Object* = nullptr,
                       float = -2.f, bool = false, SweepContact = SweepContact::Any,
                       const Vec3* requested_delta = nullptr,
                       const LineTraceQuery* query = nullptr) const;
    bool point_check(const Vec3&, const Vec3&, CollisionHit* = nullptr, bool complex = false,
                     const CollisionActorFilter* filter = nullptr) const override;
    bool component_box(const Object*, Vec3*, Vec3*) const override;
    bool overlaps_component(const Object*, const Vec3&, const Vec3&) const override;
    bool may_meet(const Vec3&, const Vec3&, uint8_t wanted, uint8_t (*marks)(const Object*)) override;
    const CollisionStats& stats() const override { return stats_; }
    bool contains(const Vec3&, float) const override;
    bool triangle_vertices(size_t index, Vec3 out[3]) const;
    void each_hull(const Vec3& lo, const Vec3& hi, const LineTraceQuery* query,
                   const std::function<void(const CollisionGeometry::WorldHull&)>& visit) const {
        for (const auto& e : levels_) e.geometry->each_hull(lo, hi, query, visit);
    }
    bool mesh_faces(const Object* component, const Vec3& lo, const Vec3& hi, const CollisionGeometry::FaceVisit& visit) const override {
        for (const auto& e : levels_) if (e.geometry->mesh_faces(component, lo, hi, visit)) return true;
        return false;
    }
    bool bsp_faces(const Vec3& from, const Vec3& to, const CollisionGeometry::FaceVisit& visit) const override {
        for (const auto& e : levels_) if (e.geometry->bsp_faces(from, to, visit)) return true;
        return false;
    }
    const CollisionGeometry* level(const std::string&) const;
    void each_level(const std::function<void(const std::string&, const CollisionGeometry&)>& visit) const {
        for (const auto& e : levels_) visit(e.name, *e.geometry);
    }
    size_t size() const { return levels_.size(); }
    size_t fallbacks() const { return fallbacks_; }
private:
    struct Entry {
        std::string name;
        std::unique_ptr<CollisionGeometry> geometry;
        size_t next_tree = 0, triangle_base = 0;
    };
    std::vector<Entry> levels_;
    // The geometry of marked actors, one list for all levels. Emptied with the windows, when a level comes or goes.
    struct Marked { uint32_t level; CollisionGeometry::MarkedGeometry at; };
    std::vector<Marked> marked_;
    uint8_t (*marked_by_)(const Object*) = nullptr;

    // Repeated short pawn sweeps visit the same few static primitives
    // across a large number of streamed levels. Cache no collision result.
    struct TraceWindow {
        struct Range { uint32_t level, base, first, count; };
        Vec3 center{}, span{};
        std::array<Range, 32> ranges;
        std::array<uint32_t, 192> indices;
        mutable alc3::WindowClip clip;
        size_t used = 0;
        bool complete = false;
    };
    const TraceWindow* nearby(const Vec3& start, const Vec3& delta, const Vec3& extent) const;
    // Longer casts, such as a runner's hands, have a few wider windows of their
    // own. They must not push out the ones that floor checks and steps use.
    mutable std::vector<TraceWindow> windows_, wide_windows_;
    mutable std::unique_ptr<alc3::ProjectionCache> projections_;
    mutable size_t next_window_ = 0, next_wide_window_ = 0;
    mutable bool visiting_window_ = false;
    struct RayHint {
        uintptr_t key = 0;
        uint32_t level = UINT32_MAX, instance = UINT32_MAX;
        RayPurpose purpose{};
    };
    std::array<RayHint,64> ray_hints_{};
    std::array<RayHint,128> light_hints_{};  // a caller for each lamp of each person: they would push the others out
    bool all_instanced_ = false;
    bool all_solids_ = false;
    size_t first_tree_ = 0;  // levels_.size() ends the chain
    CollisionHit first_contact(const Vec3& a, const Vec3& b, const Vec3& extent, const Object* only, float min_z, bool cull,
                               SweepContact contact, const LineTraceQuery& query) const;
    size_t first_in_octree(const std::vector<CollisionHit>& hits, const Vec3& a, const Vec3& b, const Vec3& extent) const;
    void clear_windows();
    CollisionStats stats_;
    size_t fallbacks_ = 0;
    LevelCollisionSourceHashes source_hashes_;
    bool check_corners(const std::string&, const CollisionGeometry&, std::string*) const;
    void message(const std::string& s) const;
    void update_stats();
};
void set_level_collision_world(std::unique_ptr<LevelCollisionWorld> world);
LevelCollisionWorld* level_collision_world();
} // namespace amr
