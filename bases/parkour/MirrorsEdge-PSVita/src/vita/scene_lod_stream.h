#pragma once

#include "vita/draw_reach.h"
#include "vita/scene_lod.h"
#include "vita/second_view.h"
#include <functional>

namespace amr { namespace vita {

// Non-owning input for both a regular sidecar and a checked resident span.
// The arrays outlive the stream. Selection and upload never mutate them.
template<class T> struct LodArray {
    const T* first;
    size_t count;
    const T& operator[](size_t i) const { return first[i]; }
    size_t size() const { return count; }
    const T* data() const { return first; }
};
struct LodView {
    LodArray<uint32_t> groups;
    LodArray<SceneLodCluster> clusters;
    LodArray<uint32_t> indices;
    LodArray<uint8_t> exact_groups;
    LodArray<uint16_t> relative{};
};

// Every group of a level, and every text of one that is streamed, gets memory of its own when the level is
// read, as before. display_apart.flag on the console, ME_DISPLAY_APART on the host.
extern bool display_apart;

// One retired GXM index buffer, partitioned by each group's LOD0 capacity.
// Selection history is independent of upload history: deferral must not change
// hysteresis. A draw is published only after all its indices are resident.
class SceneLodStream {
public:
    static constexpr size_t kFrameBytes = 128 * 1024;
    SceneLodStream() = default;
    SceneLodStream(SceneLodStream&&) = default;  // A copy would share the members of the groups.
    SceneLodStream& operator=(SceneLodStream&&) = default;
    struct Update {
        size_t bytes = 0, groups = 0;
    };

    // The sidecar must have passed load_scene_lods. source and centers are
    // consumed during reset only. The caller owns the buffer and must retire
    // every GPU read before reset/upload. Seed complete LOD0 during scene load.
    bool reset(const SceneLods& lods, const std::vector<SceneDraw>& source,
               const std::vector<float>* centers, const SceneLodOptions& options,
               void* index_buffer, size_t index_bytes);
    bool reset_view(LodView lods, const std::vector<SceneDraw>& source,
               const std::vector<float>* centers, const SceneLodOptions& options,
               void* index_buffer, size_t index_bytes, std::vector<uint32_t> logical = {});

    // How far the draws of the source are drawn (draw_reach.h), after reset. Not for a draw that moves: no such
    // object of the game has a distance, and it stays out of the spatial tree.
    bool set_reaches(const DrawReaches::Level& level);

    void select(const Camera& cam, float width, float aspect, float bias,
                bool force_rebuild = false);
    // Publish every visibility entry first, even within a partially visible
    // group. Only refinement and eviction share the soft byte budget. One
    // oversized group may consume that budget alone to guarantee progress.
    // One queue for all visible levels. Build the next ranges in cached
    // memory while the GPU reads the previous ones. The retire callback
    // owns the barrier, even if a visibility entry exceeds the soft budget.
    class Writes {
        struct Range { void* to; size_t offset, size; };
        std::vector<uint8_t> bytes_;
        std::vector<Range> ranges_;
        std::function<void()> retire_;
        bool overflow_ = false;
        using Clock = uint64_t (*)();
        Clock clock_ = nullptr;
        uint64_t copy_us_ = 0;
    public:
        void begin(std::function<void()> retire, Clock clock = nullptr);
        uint64_t copy_us() const { return copy_us_; }
        template<class F> bool overlaps(F test) const {
            if (overflow_) return true; // further copies go directly into the arena
            for (const auto& range : ranges_) if (test(range.to, range.size)) return true;
            return false;
        }
        void copy(void* to, const void* from, size_t bytes);
        void finish();
    };
    Update upload(size_t byte_budget = kFrameBytes, Writes* writes = nullptr);

    // The still scenery of another view, at the end of `out`. Nothing here changes for the main view. A draw that moves is
    // not in it: draws() always holds all of it. Needs index16.
    void look(const SecondView& view, float bias, SecondList& out) const;

    const std::vector<SceneDraw>& draws() const { return draws_; }
    const std::vector<float>& centers() const { return centers_; }
    // The bounds of each cluster that is shown by the group of a draw of draws().
    template<class See> void shown_clusters(size_t draw, See see) const {
        for (const auto i : groups_[draw_groups_[draw]].members)
            if (desired_[i] >= 0) see(lods_.clusters[i].bounds);
    }
    // The bounds of all the clusters of that group, shown or not. The first call makes those of every group.
    const SceneBounds& group_box(size_t draw);
    const std::vector<int8_t>& selection() const { return desired_; }
    const std::vector<int8_t>& applied() const { return applied_; }
    size_t pending() const { return pending_; }
    size_t capacity_bytes() const { return capacity_bytes_; }
    size_t max_group_bytes() const { return max_group_bytes_; }

private:
    struct Range { uint32_t lo = UINT32_MAX, hi = 0, min_high = UINT32_MAX; };
    struct Group {
        SceneDraw draw;
        // Its clusters: a part of members_, or `own` with display_apart.
        struct Members {
            uint32_t* first = nullptr;
            size_t count = 0;
            uint32_t* begin() const { return first; }
            uint32_t* end() const { return first + count; }
            size_t size() const { return count; }
        } members;
        std::vector<uint32_t> own;
        // Nearly all groups show one draw: it needs no memory of its own.
        bool single = false;
        SceneDraw only;
        std::array<float, 3> only_center{};
        std::vector<SceneDraw> draws;  // The others.
        std::vector<float> centers;
        std::array<float, 3> center{};
        uint32_t start = 0, capacity = 0, wanted = 0, differences = 0;
        uint32_t missing = 0; // Desired members absent from the published slice.
        // A fixed U16 window can retain its payload even with no active draw.
        uint32_t fixed_base = UINT32_MAX, resident_count = 0;
        bool exact = false, force = false, appended = false;
    };
    struct Node {
        SceneBounds bounds;
        float diam2 = 0.f;
        uint32_t begin, end, left = 0, right = 0;
        bool was_outside = false;
        uint8_t tower_mask = 0; // one bit per leaf, nonzero on ancestors
    };
    struct Tower {
        SceneBounds bounds;
        float height2;
        bool protect = false;
    };
    struct Leaf {
        SceneBounds bounds;
        float diam2 = 0.f;
        float err1_sq = 0.f;
        float err2_sq = 0.f;
        uint32_t cluster = 0;
    };
    struct View;
    void partition_groups();
    uint32_t build_node(uint32_t begin, uint32_t end);
    void visit(uint32_t node, const View& view, unsigned planes);
    void set_choice(uint32_t i, int8_t level);
    size_t rebuild(Group& group, Writes* writes = nullptr);
    size_t update_fixed_window(Group& group, Writes* writes);
    void flatten();
    void windowed(Group& group);
    void sequential(Group& group);
    void emit(Group& group, SceneDraw draw, Range vertices, const float* center, size_t n);
    void pack(const uint32_t* src, uint32_t count, uint32_t at, uint32_t base);

    std::array<uint32_t,3> triangle(const SceneLodCluster& c, uint32_t first) const;
    void copy_range(const SceneLodCluster& c, uint32_t first, uint32_t n, uint32_t* dst) const;
    void pack_range(const SceneLodCluster& c, uint32_t first, uint32_t n, uint32_t at, uint32_t base);
    uint32_t physical_base(uint32_t low) const;
    std::vector<uint32_t> bases_, logical_;
    LodView lods_{};
    void* buffer_ = nullptr;
    SceneLodOptions options_;
    bool has_centers_ = false, has_view_ = false;
    Camera camera_;
    float width_ = 0, aspect_ = 0, bias_ = 0;
    size_t cursor_ = 0, pending_ = 0, capacity_bytes_ = 0, max_group_bytes_ = 0;
    std::vector<uint32_t> members_;
    std::vector<Group> groups_;
    std::vector<uint32_t> draw_groups_; // Of each entry of draws_.
    std::vector<SceneBounds> group_boxes_; // Empty until group_box.
    std::vector<uint32_t> bucket_; // Cluster -> stream group, independent of cooked group.
    std::vector<int8_t> resident_; // Levels in fixed windows, including hidden slices.
    std::vector<std::array<Range, 3>> ranges_;
    std::vector<uint32_t> spatial_;
    std::vector<Node> nodes_;
    std::vector<Tower> towers_;
    std::vector<uint32_t> tower_by_draw_;
    std::vector<Leaf> leaves_;
    DrawReaches::Rows reaches_;
    std::vector<uint8_t> gone_;  // each source draw, for this camera. Empty without reaches.
    std::vector<int8_t> leaf_desired_;
    std::vector<int8_t> desired_, applied_;
    std::vector<SceneDraw> draws_;
    std::vector<float> centers_;
    std::vector<uint16_t> stage16_;
    std::vector<uint32_t> stage32_;
    // Reused scratch for exact greedy 64K windows.
    struct Window {
        uint32_t base, end, count = 0, start = 0, next = 0;
        float center[3]{};
    };
    std::vector<Window> windows_;
};

}} // namespace amr::vita
