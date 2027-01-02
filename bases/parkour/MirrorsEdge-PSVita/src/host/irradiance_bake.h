// Offline flat-normal irradiance atlas. Charts get private rectangles/gutters;
// overlapping source sampling footprints never overwrite another chart's scale.
#pragma once
#include "core/texture.h"
#include <array>
#include <string>
#include <vector>
namespace amr {
struct IrradianceChart {
    std::string color_texture, direction_texture;
    float color_scale[3]={1,1,1}, direction_scale[3]={1,1,1};
    // Bounds of the already-half-quantized source atlas UVs actually submitted.
    float min_uv[2]={1e30f,1e30f}, max_uv[2]={-1e30f,-1e30f};
};
struct IrradiancePlacement {
    int page=-1;
    float scale[2]={1,1}, bias[2]={0,0}; // source atlas UV -> baked atlas UV
};
struct IrradianceBake {
    std::vector<TextureData> pages;
    std::vector<IrradiancePlacement> placements;
    size_t source_bytes=0, output_bytes=0, shared_source_texels=0;
    size_t different_scale_shared_texels=0;
    float peak=0;
    std::array<size_t,3> factor_charts{}; // factors 1,2,4
};
bool bake_irradiance(const std::vector<IrradianceChart>& charts,
                     const std::string& texture_dir, const std::string& name,
                     int samples_per_source_texel, IrradianceBake* out, std::string* error, int divisor = 1, bool mip_safe = false);
}
