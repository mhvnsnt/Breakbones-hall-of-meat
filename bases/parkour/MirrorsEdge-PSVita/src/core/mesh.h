// Render geometry of the cooked level: UStaticMesh LOD0 vertex/index streams
// and the UModel BSP surfaces, decoded from the big-endian console cooks.
//
// Static mesh LOD0 (package version 690, ArVer 690) is serialised as:
//   FByteBulkData (16 bytes; empty for these meshes)
//   TArray<FStaticMeshSection>   [count][section...], including optional
//                                PS3 arrays after each section's ranges
//   FStaticMeshVertexStream      [VertexSize][NumVerts][bulk 12-byte positions]
//   FStaticMeshUVStream          [NumTexCoords][ItemSize][NumVerts]
//                                [bUseFullPrecisionUVs][bulk ItemSize items]
//   FStaticMeshColorStream       [ItemSize][NumVerts] (no data when 0)
//   NumVerts (int32)
//   FIndexBuffer                 [revision][index count][uint16 indices]
// A UV item is two FPackedNormals (tangent, normal) followed by NumTexCoords
// UV pairs (half floats, or float pairs when bUseFullPrecisionUVs is set).
// Positions are three big-endian float32. Indices are big-endian uint16.
//
// Xenon FPackedNormal stores x in byte 3, y in byte 2, z in byte 1. The
// PS3 LOD0 stream reverses each normal word. UVs retain big-endian order.
//
// UModel BSP: Nodes (64 bytes) fan-triangulate Verts[pVertex] -> Points. Each
// node names a 60-byte surface record. The record in this cook holds the
// material, PolyFlags, six indices (base point, normal, diffuse U, diffuse V,
// lightmap U, lightmap V) into the model's Points/Vectors arrays, the plane
// normal and plane W, a lightmap scale and two unread ints. See docs/SCENE.md.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "objects.h"
#include "package.h"
#include "ue_math.h"
#include "vm.h"  // Vec3

namespace amr {

class Linker;

// pos starts just past the 36-byte fixed part of one LOD0 section. Advance
// past the fragment ranges and platform payload shared by render and kDOP.
bool skip_mesh_section_tail(const uint8_t* data, size_t size, size_t& pos, bool* ps3 = nullptr);

// --- vertex decoders (unit tested on synthetic data) -----------------------
float half_to_float(uint16_t h);
uint16_t float_to_half(float f);
// Decodes one FPackedNormal (four bytes as stored) to a unit-ish vector.
Vec3 decode_packed_normal(const uint8_t packed[4]);
// Inverse; components are clamped and the spare byte is 0xFF.
void encode_packed_normal(const Vec3& n, uint8_t packed[4]);
// Big-endian float32 xyz.
Vec3 decode_position_f32(const uint8_t* p);
// Big-endian half2.
void decode_uv_half2(const uint8_t* p, float* u, float* v);
void decode_uv_float2(const uint8_t* p, float* u, float* v);

struct RenderVertex {
    Vec3 pos{0, 0, 0};
    Vec3 normal{0, 0, 1};
    Vec3 tangent{1, 0, 0};
    float u = 0.0f, v = 0.0f;
    float u2 = 0.0f, v2 = 0.0f;
};

struct RenderSection {
    Object* material = nullptr;  // null for the "None" material
    uint32_t first_index = 0;    // into RenderMesh::indices
    uint32_t index_count = 0;    // 3 per triangle
    int32_t source_index = 0;    // section's Index field
};

// Default slot on a v536 mesh. Cache only the package-local material references.
Object* me_mesh_material(Linker& lk, Object* mesh, int32_t slot);
void me_section_materials(std::vector<RenderSection>& sections);  // as the PC program finds them

struct RenderMesh {
    std::string name;
    std::vector<RenderVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<RenderSection> sections;
    uint32_t num_tex_coords = 0;
    bool full_precision_uvs = false;
    bool ok = false;
    // PC meshes have up to four channels, and may select channel 2 as their
    // atlas UV. Do not expand the shared RenderVertex layout (also used for
    // the console BSP): channels 2 and 3 are here.
    std::array<std::vector<std::array<float, 2>>, 2> more_uvs;
    std::vector<uint32_t> vertex_colors;
    int32_t lightmap_channel = 0;
    Vec3 bounds_origin{};  // of the bounds in the PC file

    std::array<float, 2> uv(size_t vertex, int channel) const {
        const auto& v = vertices.at(vertex);
        if (channel == 0) return {v.u, v.v};
        if (channel == 1) return {v.u2, v.v2};
        return more_uvs.at(size_t(channel) - 2).at(vertex);
    }
};

// Parses LOD0. `pos` points at the LOD count (after InternalVersion) inside one
// UStaticMesh export body. `pkg`/`lk` are used only to resolve section material
// refs; pass null to leave them unresolved (synthetic tests). The body must be
// resident, so load levels with Package::Mode::kWhole.
bool read_static_mesh_lod0(const uint8_t* data, size_t size, size_t pos, Package* pkg,
                           Linker* lk, RenderMesh* out, std::string* error);
bool load_static_mesh(Linker& lk, Object* mesh, RenderMesh* out, std::string* error);

// PC Beast data is not interchangeable with the console's two-texture bind.
// Keep each coefficient and its RGB scale in serialized order until shading.
struct MeLightMap {
    enum class Type : uint32_t { None, Vertex, Atlas };
    Type type = Type::None;
    Object* planes[4] = {};
    float scales[4][3] = {};
    float uv_scale[2] = {};
    float uv_bias[2] = {};
    std::vector<std::array<uint32_t, 3>> directional;
    std::vector<uint32_t> simple;
};
bool read_me_lightmaps(Linker& lk, Object* component, std::vector<MeLightMap>* lods,
                       std::string* error);
// What a DecalComponent of a PC level stores: for each surface that the decal lies on, the triangles of that
// surface, already cut to the frame of the decal. A piece on a mesh is in the space of the mesh; a piece on
// the BSP is in the frame of the decal: distance, tangent, binormal.
struct MeDecalPiece {
    Object* receiver = nullptr;
    std::vector<Vec3> points;
    std::vector<std::array<float, 2>> uvs;
    std::vector<uint16_t> indices;
};
bool read_me_decal(Linker& lk, Object* component, std::vector<MeDecalPiece>* pieces, std::string* error);
// The first native LOD0 element in cook order, gated by the separate LODInfo count.
// Retain compact collision-material references, not native mesh bodies.
void retain_static_mesh_trace_data(Object* mesh);
Object* static_mesh_trace_body(Linker& lk, Object* mesh);
size_t static_mesh_trace_slots(Object* mesh);
// True if signed kDOP decoding could have dropped legitimate triangles.
bool static_mesh_may_use_wide_indices(Object* mesh);
int32_t static_mesh_trace_section(Object* mesh, int32_t triangle);
Object* static_mesh_trace_slot(Linker& lk, Object* mesh, size_t slot);
Object* static_mesh_first_material(Linker& lk, Object* mesh);
int32_t read_static_mesh_first_material_ref(const uint8_t* data, size_t size, size_t model_count_offset);

// One StaticMeshComponent's cooked lightmap binding. The component's native
// tail holds LODData[0] with an inline FLightMap2D: three (texture, scale
// vector) slots and a CoordinateBias/CoordinateScale pair. In this cook the
// first slot names NormalizedAverageColor (the light colour, normalized) and
// the second DirectionalMaxComponent (three directionality values); the third
// is empty. The UV transform used by the engine is `uv_lm * scale + bias`.
struct LightMapBinding {
    Object* color = nullptr;        // NormalizedAverageColor0_*
    Object* directional = nullptr;  // DirectionalMaxComponent0_*
    float color_scale[3] = {1, 1, 1};
    float directional_scale[3] = {1, 1, 1};
    float uv_scale[2] = {1, 1};
    float uv_bias[2] = {0, 0};
    bool two_textures = false;
    bool valid = false;
};

// Reads the binding from one StaticMeshComponent export body. The package must
// be whole (the native tail is cooked data). Components without precomputed
// lighting return false and leave *out invalid.
bool read_static_mesh_component_lightmap(Linker& lk, Object* component, LightMapBinding* out,
                                         std::string* error);

struct BspDraw {
    Object* material = nullptr;
    uint32_t poly_flags = 0;
    uint32_t first_index = 0;
    uint32_t index_count = 0;
    // Cooked node index (the lightmap binding is stored per node by the
    // level's ModelComponents) and the surface whose lightmap rectangle the
    // node belongs to.
    int32_t node = -1;
    int32_t surface = -1;
};

struct BspMesh {
    std::string name;
    std::vector<RenderVertex> vertices;  // world space
    std::vector<uint32_t> indices;
    std::vector<BspDraw> draws;
    size_t nodes = 0;
    size_t surfaces = 0;
    size_t triangles = 0;
    bool ok = false;
};

// The tree of a PC level model with the hulls of its solid leaves, as the package has them.
struct BspTree {
    struct Node {
        Vec3 normal;
        float w;
        int32_t back, front, coplanar, leaf, surface;  // leaf: first of its numbers in leaf_hulls, -1 none
        uint8_t vertices, flags;
    };
    std::vector<Node> nodes;
    std::vector<int32_t> materials;   // of each surface, a reference of the level
    std::vector<int32_t> leaf_hulls;  // per hull: nodes (bit 30 turns the plane), -1, the bits of six bounds
    bool root_outside = false;
};
bool load_me_bsp_tree(Linker& lk, Object* model, BspTree* out, std::string* error);

// v536 ModelComponent bindings, indexed by node in the owning level model. The scene
// cook can also request the owning components to test their decal flags.
bool read_me_bsp_lightmaps(Linker& lk, Object* model, const BspMesh& bsp,
                           std::vector<MeLightMap>* maps, std::string* error,
                           std::vector<Object*>* receivers = nullptr);

// One ModelComponent element's cooked FLightMap2D, keyed by the BSP node whose
// vertices it lights. `uv_scale`/`uv_bias` are the cooked CoordinateScale/Bias
// that map the node's stored lightmap coordinate into the packed page.
struct BspNodeLightmap {
    int32_t node = -1;
    Object* color = nullptr;        // NormalizedAverageColor page
    Object* directional = nullptr;  // DirectionalMaxComponent page
    Object* material = nullptr;     // element material (cross-check only)
    float color_scale[3] = {1, 1, 1};
    float directional_scale[3] = {1, 1, 1};
    float uv_scale[2] = {1, 1};
    float uv_bias[2] = {0, 0};
    bool valid = false;
};

// Decodes the cooked elements of one UModelComponent export: each element is an
// inline FLightMap2D followed by its component/material references and the BSP
// node indices it lights. The engine assigns one element per material, so the
// node list is the surface group's membership.
bool read_model_component_lightmaps(Linker& lk, Object* component,
                                    std::vector<BspNodeLightmap>* out, std::string* error);

// One decoded 60-byte BSP surface.
struct BspSurfaceData {
    int32_t reference = 0;  // the material as the package names it
    Object* material = nullptr;
    uint32_t poly_flags = 0;
    int32_t base_point = -1;
    int32_t normal_vector = -1;
    int32_t tex_u_vector = -1;
    int32_t tex_v_vector = -1;
    // The cooked editor FBspSurf fields after TextureV are `iBrushPoly` and the
    // owning brush actor, not lightmap texture vectors; the older converter
    // read them as a lightmap basis, which is why every surface's "V" vector
    // was index 0. The BSP lightmap coordinate is the cooked FVert
    // shadow-map coordinate instead (see read_model_component_lightmaps).
    int32_t brush_poly = -1;
    int32_t brush_actor = -1;
    Vec3 normal{0, 0, 1};
    float plane_w = 0.0f;
    float shadow_map_scale = 0.0f;
};

// The v536 draw buffer has a fixed fan order. Collision uses plane-facing
// triangles for one-sided floor and wall tests.
enum class BspUse { Render, Collision };

// Parses the UModel body; `pos` points at its FBoxSphereBounds.
bool read_bsp_model(const uint8_t* data, size_t size, size_t pos, Package* pkg, Linker* lk,
                    BspMesh* out, std::string* error, BspUse use = BspUse::Render);
bool load_bsp(Linker& lk, Object* model, BspMesh* out, std::string* error,
              BspUse use = BspUse::Render);

// UE3 BSP texture coordinate of a world point: dot(P - Base, TextureU),
// dot(P - Base, TextureV). The cooked vectors are per world unit; divide by
// `scale` (128, UE's default texture size) to get texture units.
void bsp_surface_uv(const Vec3& point, const Vec3& base, const Vec3& tex_u, const Vec3& tex_v,
                    float scale, float* u, float* v);

// BSP coordinates are world projections and can reach the hundreds, too large for a half float.
// A triangle may move by whole repeats of its texture, and only by that: a material that tiles by
// .19 repeats every 5.26 units, so the shift is taken after the tiling. `lead` is the first vertex
// of the triangle. BSP triangles share no vertex.
inline std::array<float, 2> bsp_uv_shift(const RenderVertex& lead, float tiling_u, float tiling_v) {
    return {std::floor(lead.u * tiling_u), std::floor(lead.v * tiling_v)};
}
// The same for textures with a tiling of 1, applied to a whole model.
void shift_bsp_uv(BspMesh& bsp);

}  // namespace amr
