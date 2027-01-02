// Render-only batching. The VSC stays lossless v3; draw constants become a
// second vertex stream at upload, so components sharing atlas pages can batch.
#pragma once
#include "vita/scene_file.h"
namespace amr { namespace vita {
struct SceneLightScale {
    float color[3] = {1,1,1};
    float direction[3] = {1.0f/3,1.0f/3,1.0f/3};
};
// Retains blended draw boundaries/order and binding ownership; never crosses
// an atlas/material/state boundary or the uint16 local-index vertex limit.
// Baked conversion keeps original half UV2 in the VSC; upload remaps to
// float32 at offsets 16/20 except on water and vertex-lit draws, which retain their input bytes.
void irradiance_vertex_uv(const SceneVertex& v,float* u,float* w);
// Pass an rvalue after sidecar validation to reuse the source vertex buffer.
bool batch_irradiance_scene(SceneData input,SceneData* output,std::string* error, bool preserve_draws = false);
bool batch_lit_scene(const SceneData& input, SceneData* output,
                     std::vector<SceneLightScale>* scales, std::string* error);
}}
