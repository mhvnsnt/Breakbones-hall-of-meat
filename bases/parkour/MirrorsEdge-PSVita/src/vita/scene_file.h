// Reader for the level's Vita scene file (docs/SCENE.md): a flat, little-endian
// draw list written by amr_meshes. Positions and UVs are already in world space
// (UE units, Z up); indices are 16-bit and local to each draw's first_vertex.
//
// This reader is deliberately free of <psp2/...> so it builds on the host and
// the Vita alike; render.cpp uploads the result to GXM.
#pragma once

#include "core/scene_binding.h"
#include "vita/scene_storage.h"
#include "vita/surface_effect.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace amr {
namespace vita {

struct SceneVertex {
    float x = 0, y = 0, z = 0;      // world position, UE units (cm), Z up
    uint16_t u = 0, v = 0;          // diffuse UV, half float bits
    // For kMaterialVertexLight the final eight bytes are RGBA halfs instead.
    // With depth emission they hold U8N RGB light, 255 and half2 detail UV.
    // A beam of light packs the last twelve its own way, see core/me_beam.h.
    uint8_t nx = 0, ny = 0, nz = 0; // packed normal, byte/127.5 - 1
    uint8_t reserved = 0;
    uint16_t u2 = 0, v2 = 0;        // second UV set (lightmap candidate)
};
static_assert(sizeof(SceneVertex) == 24, "VSC1 vertex is 24 bytes");

struct SceneDraw {
    int32_t binding_index = -1; // v3 only; -1 retains static rendering
    uint32_t first_index = 0;   // into SceneData::indices
    uint32_t index_count = 0;   // 3 per triangle
    uint32_t first_vertex = 0;  // into SceneData::vertices
    uint32_t vertex_count = 0;
    int32_t material_index = -1;
    uint32_t flags = 0;         // low bit: 0 static mesh, 1 BSP
    int32_t lightmap_index = -1;  // into SceneData::lightmaps, -1 = unlit
};

// Hidden InterpActors still need their baked pose when gameplay unhides them.
constexpr uint32_t kSceneInitiallyHidden = 1u << 1;
// Set when a level is read, never in a file: a beam of light that gives no light from behind (vita/beam_sides.h).
constexpr uint32_t kSceneDarkBehind = 1u << 2;

// A decal: the surface under it is in the same place, so it needs a small pull toward the eye (vita/decal.h).
constexpr uint32_t kSceneDecal = 1u << 3;
// The decal lies on glass. It follows the draws of that glass in the file, and is blended right after them.
constexpr uint32_t kSceneDecalOnGlass = 1u << 4;
// The decal can brighten: the frame is multiplied by colour plus alpha, from 0 to 2, and not by the colour.
constexpr uint32_t kSceneDecalBrightens = 1u << 5;
// The binding of the draw only says when it shows (SceneBinding::late). The cook sets this: it has levels of detail and a
// fixed place, like a draw without a binding.
constexpr uint32_t kSceneStandsStill = 1u << 6;
// The lighting channels of the mesh are in the bits from 8 on, as in its component. Without this bit it has the ones of a
// common wall (BSP or Static).
constexpr uint32_t kSceneOwnChannels = 1u << 7;
constexpr uint32_t scene_channel_flags(uint32_t channels) { return kSceneOwnChannels | channels << 8; }
inline uint32_t scene_draw_channels(const SceneDraw& d, uint32_t common) {
    return d.flags & kSceneOwnChannels ? d.flags >> 8 : common;
}
inline bool scene_draw_moves(const SceneDraw& d) { return d.binding_index >= 0 && !(d.flags & kSceneStandsStill); }

// Material flags in the scene file.
enum : uint32_t {
    kMaterialTwoSided = 1,
    kMaterialMasked = 2,
    kMaterialTranslucent = 4,
    kMaterialAdditive = 8,
    kMaterialModulate = 16,
    kMaterialVertexLight = 32,
    kMaterialRunnerVision = 64,
    kMaterialConstantOpacity = 128,  // VSC1 v3: flags bits 8..15 hold UNORM8 alpha
};

// Coefficient scenes retain the cooked binding/affine as metadata: source UV2
// is already transformed. With flag 2, this is a baked irradiance chart; scales
// are unity and the affine maps source half UV2 to the new atlas once at upload.
// See docs/LIGHTING.md for the flat-normal bake and filtering qualification.
struct SceneLightmap {
    int32_t texture_index = -1;              // colour coefficient or baked irradiance .vtex
    int32_t directional_texture_index = -1;  // DirectionalMaxComponent .vtex
    float color_scale[3] = {1, 1, 1};
    float directional_scale[3] = {1, 1, 1};
    float uv_scale[2] = {1, 1};
    float uv_bias[2] = {0, 0};
    uint32_t flags = 0;  // 1: directional pair; 2: baked irradiance chart
    std::string name;
};

struct SceneMaterial {
    int32_t texture_index = -1;  // into SceneData::textures, -1 = none
    uint32_t flags = 0;
    std::string name;
    // v3 material bytes 12..23 are shared by two mutually exclusive paths.
    // Runner materials store their target colour. Ordinary ones can store
    // the linear base multiplier when their unused emission byte is 0xff.
    float loi_color[3] = {};

    std::string runner_actor;  // v3 opt-in path following the material name in the string table
    // Runtime only. A second unlit picture at the same UV, mixed in linear light.
    int fade_texture = -1;
    float fade_weight = 0;
    float runner_strength = 0; // frame snapshot, never serialized

    std::shared_ptr<const SurfaceEffect> surface;
    float opacity_scale = 1.f;  // snapshot of a final scalar multiplier, never serialized

    bool depth_emission() const { return surface && surface->emission.rate>0; }
    template<class Remap> void remap_emission(Remap remap) {
        if (!depth_emission()) return;
        auto local=std::make_shared<SurfaceEffect>(*surface);
        auto& e=local->emission;
        e.texture=remap(e.texture);
        if (e.addition>=0) e.addition=remap(e.addition);
        surface=std::move(local);
    }
    static constexpr uint32_t kBaseTint = 0xff000000u;
    bool has_base_tint() const {
        return (flags & (kMaterialRunnerVision | kBaseTint)) == kBaseTint;
    }
    // A modulating card without a texture: frame *= 1 + slope * max(depth - start, 0),
    // with the slope and start in place of the tint.
    bool has_depth_gain() const {
        return (flags & kMaterialModulate) && texture_index < 0 && has_base_tint();
    }
    // An additive material the cook understood: its colour is linear light in
    // the base tint. A beam (core/me_beam.h) also marks its vertices, whose last
    // twelve bytes are then its own. Other additive ones keep the fixed dim tint.
    bool has_added_light() const { return (flags & kMaterialAdditive) && has_base_tint(); }
    bool is_beam() const { return has_added_light() && (flags & kMaterialVertexLight); }
    float base_color(int channel, bool textured) const {
        if (has_base_tint() && (textured || texture_index < 0)) return loi_color[channel];
        return textured ? 1.f : .1f;
    }
    float vision_amount(bool preview) const {
        return (flags & kMaterialRunnerVision) ? (preview ? 1.f : runner_strength) : 0.f;
    }
    // VSC1 v3 reserves the top two flag bytes for PC light coefficients
    // in hundredths. A zero high word preserves ordinary unscaled lighting.
    float diffuse_gain() const {
        const unsigned gain = (flags >> 16) & 255;
        return gain ? float(gain) / 100.f : 1.f;
    }
    float emitted_light(bool preview) const {
        return float(flags >> 24) / 100.f * vision_amount(preview);
    }
    float opacity() const {
        return (flags & kMaterialConstantOpacity) ? float((flags >> 8) & 255) / 255.f : opacity_scale;
    }
    float sampled_opacity(float alpha) const {
        return (flags & kMaterialConstantOpacity) ? opacity() : alpha * opacity_scale;
    }
};

// Scene file header flags.
enum : uint32_t {
    kScene16BitLocalIndices = 1,
    kSceneZUp = 2,
    kSceneBakedWorldTransforms = 4,
    kSceneBakedIrradiance = 8, // LM UV scale/bias remaps the original half UV2
    kSceneGpuIrradianceUv = 16, // runtime only: offsets 16/20 are float32 UV2
    kSceneDistinctMaterials = 32, // preserve material identity even with shared textures
    kSceneRunnerActors = 64, // each Runner Vision material belongs to one actor
};

struct SceneData {
    uint32_t flags = 0;
    float bounds_min[3] = {0, 0, 0};
    float bounds_max[3] = {0, 0, 0};
    std::vector<SceneBinding> bindings;
    SceneArray<SceneVertex> vertices;
    SceneArray<uint16_t> indices;
    std::vector<SceneDraw> draws;
    std::vector<SceneMaterial> materials;
    std::vector<SceneLightmap> lightmaps;
    std::vector<std::string> textures;  // "<Name>.vtex" entries
    size_t file_bytes = 0;

    // Totals derived from draws, for logging.
    size_t triangle_count() const;
    size_t textured_draws() const;
    size_t two_sided_draws() const;
    size_t masked_draws() const;
    size_t translucent_draws() const;
    size_t additive_draws() const;
    size_t modulate_draws() const;
    size_t lightmapped_draws() const;
};

// Reads and validates one .vsc file. On failure, also when memory is short,
// sets *error and returns false.
bool load_scene_file(const std::string& path, SceneData* out, std::string* error,
                     SceneFallback fallback = SceneFallback::Block);

// Reads only the v3 mover binding table from a .vsc file without allocating
// vertex or index buffers (avoids peak heap spikes during zone swaps).
bool load_scene_bindings(const std::string& path, std::vector<SceneBinding>* out,
                         std::string* error);
// Older formats have no binding table and cannot confirm an empty plan.
bool scene_declares_no_bindings(const std::string& path, std::string* error);

}  // namespace vita
}  // namespace amr
