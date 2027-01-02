// Synchronous render-only skinning. Pose/world snapshots are owned by the
// caller until draw() joins; no worker can access the world or AnimTree.
#pragma once
#include <memory>
#include <functional>
#include "vita/alice_file.h"

#ifndef AMR_SKIN_WORKERS
#define AMR_SKIN_WORKERS 3
#endif

namespace amr { namespace vita {
struct OutfitState {
    AliceMesh mesh;
    std::vector<int> attach;
    // Destination when the caller has no renderer buffer for this piece (the
    // host tools and the tests); the game loop points `dst` at the renderer's
    // part buffer instead so the skinned vertices never take a second copy.
    std::vector<AliceDrawVertex> vertices;
    std::vector<Mat4> palette;
    std::vector<float> normal_rot;  // byte-space palette for the destination
    AliceDrawVertex* dst = nullptr;
    size_t dst_capacity = 0;
    bool ok = false;
    size_t count() const { return mesh.vertices.size(); }
    AliceDrawVertex* target() { return dst && dst_capacity >= count() ? dst : vertices.data(); }
};
void outfit_attach(const AliceMesh& body, OutfitState* outfit);

// One level skeletal actor (docs/NPC.md) to pose and skin this frame. `dst`
// holds mesh->vertices.size() vertices; the caller owns it and must keep it
// disjoint from every other job's output.
struct NpcSkinJob {
    const AliceMesh* mesh = nullptr;
    const AliceAnim* clip = nullptr;  // nullptr: draw `bind` (or the mesh bind)
    const std::vector<BoneXform>* bind = nullptr;
    float time = 0.0f;                // clip time in seconds
    Mat4 world;                       // actor transform (Location/Rotation/DrawScale)
    AliceDrawVertex* dst = nullptr;
    // False keeps the previous frame's normal word in `dst` (the position and
    // UV are still written). The caller sets it for every instance on its first
    // frame, after a clip change, and on the frames its normal turn falls on.
    bool write_normals = true;
    // Dynamic tree snapshot. Empty means bind pose. Null keeps the existing
    // placed actor local-clip path.
    const std::vector<BoneXform>* component_pose = nullptr;
};

class SkinWorkers {
public:
    // Total participants, including the calling thread; clamped to [1, 3].
    explicit SkinWorkers(unsigned participants = AMR_SKIN_WORKERS);
    ~SkinWorkers();
    SkinWorkers(const SkinWorkers&) = delete;
    SkinWorkers& operator=(const SkinWorkers&) = delete;
    unsigned participants() const;
    // A null tree mesh renders outfits only (the .van body stays on its old path).
    // Empty/wrong-sized pose draws outfits in bind pose, as before. Meshes and
    // attachment maps must remain immutable for this object's lifetime.
    // `write_normals` false keeps the previous normal bytes (positions every
    // frame, normals on the caller's schedule).
    // `jobs`, when given, are posed and skinned in the same dispatch as Alice
    // and her outfits: one lane assignment over one item list, one barrier.
    void draw(const SkelMesh* tree_mesh, const std::vector<BoneXform>& pose,
              const AliceMesh& body, const Mat4& world, AliceDrawVertex* dst,
              size_t count, std::vector<OutfitState>* outfits, bool write_normals,
              const std::vector<NpcSkinJob>* jobs);
    void draw(const SkelMesh* tree_mesh, const std::vector<BoneXform>& pose,
              const AliceMesh& body, const Mat4& world, AliceDrawVertex* dst,
              size_t count, std::vector<OutfitState>* outfits, bool write_normals = true);
    // Poses and skins the visible level actors across the same lanes: whole
    // instances are assigned by vertex count, and each lane owns its pose and
    // palette scratch. Byte-identical to the serial loop for the same inputs.
    // Joins before returning, like draw().
    void skin_npcs(const std::vector<NpcSkinJob>& jobs);
    // Vertices the last dispatch assigned to one lane (0 for a lane it skipped):
    // the game loop logs the spread so the next console run can see the balance.
    size_t lane_load(unsigned lane) const;
    // Called after the skin barrier. Borrows one idle worker and returns only
    // after both jobs complete. No skin scratch or lane statistics are reused.
    void run_auxiliary(const std::function<void()>& main, const std::function<void()>& worker);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} }
