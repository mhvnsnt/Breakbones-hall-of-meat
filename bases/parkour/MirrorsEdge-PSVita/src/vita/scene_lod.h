// VSL1 stores absolute indices. VSL2 shares draw-relative ranges.
#pragma once
#include "vita/scene_qualification.h"
#include "core/cache_hash.h"
namespace amr { namespace vita {
struct SceneLodCluster {
    uint32_t draw=0, group=0, level=0;
    SceneBounds bounds{};
    uint32_t first[3]{}, count[3]{};
    float error[3]{}; // absolute object-space quadric/attribute error
};
struct SceneLods {
    std::vector<std::string> levels;
    std::vector<uint32_t> groups; // representative source draw, baked far merge
    std::vector<SceneLodCluster> clusters;
    SceneArray<uint32_t> indices; // VSL1 and fully verified offline data
    SceneArray<uint16_t> relative; // live VSL2
    std::vector<uint8_t> exact_groups; // derived at load: bound/blended, keep draw identity
    size_t file_bytes=0;
};
bool load_scene_lods(const std::string& path,const std::string& vsc,const SceneData& scene,SceneLods* out,std::string* error,
                     bool full_verify = true, SceneFallback fallback = SceneFallback::Block);
bool compact_scene_lods(const SceneLods& data, const std::vector<SceneDraw>& draws,
                        std::vector<SceneLodCluster>& clusters, std::vector<uint16_t>& words,
                        std::string* error);
bool write_scene_lods(const std::string& path,const std::string& vsc,const SceneLods& data,std::string* error,
                      const std::vector<SceneDraw>* draws = nullptr);
// Bias is log2 screen error: +1 tolerates twice the projected error.
struct SceneLodOptions {
    bool enabled=false;
    float bias=0;
    bool merge=true, index16=false;
    float merge_extent=0; // world units; zero means unlimited
    bool index_cdram=false; // Reserve the LOD index buffer in video memory.
    bool vertex_cdram=false;
    float cull_pixels=0.f;        // Opt-in screen-diameter cull for distant micro-clusters.
    float cull_min_distance=2500.f; // Never screen-cull within this distance (UE units).
    float camera_pos_epsilon=0.f; // Skip re-select if camera moved less than this (UE units).
    float camera_ang_epsilon=0.f; // Skip re-select if yaw/pitch changed less than this (rad).
    bool set(const std::string& key,const std::string& value);
};
int scene_lod_choice(const SceneLodCluster& cluster,const Camera& camera,float viewport_width,float bias,int previous,float aspect=960.f/544.f);
// Each visible cluster emits exactly one LOD. Bound/blended draws remain exact.
// Rebuild only on a changed selection, after the previous GXM use is retired.
bool scene_lod_plan(const SceneLods& lods,const std::vector<SceneDraw>& source,
                    const Camera& camera,float width,float aspect,float bias,
                    std::vector<int>* selection,std::vector<SceneDraw>* draws,
                    std::vector<uint32_t>* indices,std::vector<float>* centroids,
                    const std::vector<float>* source_centroids=nullptr,bool force_rebuild=false,
                    const SceneLodOptions* options=nullptr);
}}
