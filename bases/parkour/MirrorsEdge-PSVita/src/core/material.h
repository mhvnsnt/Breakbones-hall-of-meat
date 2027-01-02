// Material -> diffuse texture and the simple flags the Vita renderer needs.
//
// A cooked level uses two material classes:
//   MaterialInstanceConstant  Parent plus TextureParameterValues overrides
//                             (FTextureParameterValue: ParameterName, ParameterValue)
//   Material                  Expressions array with MaterialExpressionTextureSample*
//
// The diffuse rule, applied at each level of the parent chain:
//   1. a texture parameter whose name contains diffuse/basecolor/albedo and not
//      normal/specular/mask (DiffuseMap, TilingDiffuseMap, DiffuseTexture in
//      this level);
//   2. the parent material instance, then the parent Material;
//   3. for a Material, the first texture-sample expression whose texture is a
//      2D Texture2D export and whose sampled parameter name is not a known
//      non-colour map (normal/specular/mask/opacity/emissive/tint/height/cube);
//   4. if the expression graph is empty (a stripped decal or legacy material),
//      a Texture2D export in the same package whose normalised name equals the
//      material stem plus _DM/_DMA (WoodFloor_Mat -> WoodFloor_DM,
//      KidsDrawings_Mat -> Kids_Drawings_DM). This is a name heuristic and is
//      reported by `rule`.
// A material with no such texture stays unresolved and the scene draws it with
// the default material, counted in the report.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "objects.h"

namespace amr {

class Linker;

enum class MaterialBlend : uint8_t {
    Opaque = 0,
    Masked = 1,
    Translucent = 2,
    Additive = 3,
    Modulate = 4,
};

const char* material_blend_name(MaterialBlend b);

struct MaterialCoordinates {
    int channel = 0;
    float u = 1.f, v = 1.f;
};

struct MaterialInfo {
    Object* material = nullptr;
    std::string name;
    std::string class_name;
    Object* texture = nullptr;      // diffuse Texture2D when resolved
    std::string texture_name;       // export name, e.g. WallpaperA_DM
    bool two_sided = false;
    // Tiling the cooked material applies to the texture coordinate that
    // supplied the diffuse (`BasicTexCoord`/`BasicTexCoordV` for DiffuseMap,
    // `TilingTexCoord`/`TilingTexCoordV` for TilingDiffuseMap). Mesh UV0 and
    // the BSP world projection are the untransformed source coordinate; the
    // converter multiplies them by this factor before baking the scene UV.
    float uv_scale[2] = {1.0f, 1.0f};
    bool has_loi_strength = false, has_loi_color = false;
    float loi_color[3] = {};
    MaterialBlend blend = MaterialBlend::Opaque;
    bool unresolved = true;
    std::string rule;               // which parameter/sample supplied the texture
    // PC only: a single-sampler cutout needs the selected component baked
    // into diffuse alpha. An unconnected mask is not a texture reference.
    Object* opacity_texture = nullptr;
    int opacity_channel = 3;         // RGBA
    float opacity_clip = .5f;
    int uv_channel = 0;
    // Some PC materials are shared between BSP, single-UV meshes and
    // multi-UV meshes. Decide their diffuse stream separately per section.
    std::optional<MaterialCoordinates> diffuse_uv;
    MaterialCoordinates coordinates_for_mesh(uint32_t count) const {
        if (diffuse_uv && uint32_t(diffuse_uv->channel) < count) return *diffuse_uv;
        return {uv_channel, uv_scale[0], uv_scale[1]};
    }
};

// Resolves one material object. Never returns a texture from a cube sample or
// a lightmap; those are not diffuse colour.
MaterialInfo resolve_material(Linker& lk, Object* material);

// Only an actual scalar literal connected to the PC Opacity pin. An absent
// pin, a parameter, and a texture sample all have different semantics.
std::optional<float> me_constant_opacity(Object* material);

// Only scalar products directly supported by the scene lighting paths.
// Colour gain also applies to an ordinary placement of a Runner material.
struct MeRunnerLighting {
    float gain = 1.f;
    float emission = 0.f;
};
MeRunnerLighting me_runner_lighting(const MaterialInfo& info);

// The light that LOI_Strength adds to a weapon: the colour of `texture`, on the coordinates of the
// diffuse, times `colour`, times the strength between 0 and 1. No texture when the material has none.
struct MeLoiGlow {
    Object* texture = nullptr;
    float colour[3] = {};
};
MeLoiGlow me_loi_glow(const MaterialInfo& info);

// What Runner Vision does to the paint of a body: at full strength its colour is multiplied by `colour`,
// that is, diffuse = lerp(paint, paint * LOI_Color, LOI_Strength). Nothing when a static switch of the
// instance takes the strength out.
struct MeLoiTint {
    bool on = false;
    float colour[3] = {1, 1, 1};
};
MeLoiTint me_loi_tint(const MaterialInfo& info);
// The light of their own that the guards and the arms and legs of the player have ("Southern hemisphere"). With S the colour of
// that texture, z the height of the normal, D the paint and grey(c, p) = c + p*(luminance(c) - c):
//   D * (clamp(edge - z)*grey(S, down) + share*clamp(edge + z)*grey(S, up))
// The gloss that these materials add to it is not here. share = 0: the material has no such light, or another formula.
struct MeSecondLight {
    float edge = 0, share = 0, down = 0, up = 0;
};
MeSecondLight me_second_light(Object* material);

// Verify the SP00 roof's active static switches, source UV and tile rates
// before replacing its three samples with one periodic offline composite.
bool me_roof_inputs(const MaterialInfo& info, Object*& dirt, Object*& mask);

// True when the object is a Texture2D export (not an import, not a lightmap,
// not a cube). Such a texture can have a .vtex container in
// ../amr-data/vita-textures/.
bool is_level_texture(const Object* texture);

// True when an object (or its class) is one of the material classes this
// module understands (Material, MaterialInstanceConstant, MaterialInstance).
bool is_material_object(const Object* object);

}  // namespace amr
