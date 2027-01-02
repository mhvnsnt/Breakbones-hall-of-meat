// Host tool: converts the first level's render geometry (static meshes and the
// BSP) into one Vita-ready scene file, and exports an OBJ/MTL/PNG preview plus
// software-rendered views from PlayerStart_0.
//
//   amr_meshes [--packages DIR] [--scene DIR] [--preview DIR]
//              [--textures DIR] [--views N] [--width N] [--height N]
//              [--no-obj] [--no-render] [--no-terrain] [--no-material-recovery]
//              [--ps3]  decode CookedPS3 terrain weights in the texture loader
//
// Engine.Terrain actors draw as one composited draw each (see "terrain"
// below); --no-terrain and --no-material-recovery reproduce the cook without
// them, byte for byte.
//
// The scene file (vita-scene/Chapter1_L1.vsc) is described in docs/SCENE.md.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/collision.h"
#include "core/collision_instanced.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/material.h"
#include "core/mesh.h"
#include "core/post_grade.h"
#include "vita/pc_post_math.h"
#include "vita/post_lut.h"
#include "vita/lightmap_math.h"
#include "vita/npc_light.h"
#include "vita/scene_batch.h"
#include "host/bc1_encode.h"
#include "host/bc3_alpha.h"
#include "host/irradiance_bake.h"
#include "host/scene_material.h"
#include "core/package.h"
#include "core/props.h"
#include "core/scene_binding.h"
#include "core/texture.h"
#include "vita/alice_file.h"

using namespace amr;

namespace {

const char* kBasePackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                               "AliceGame"};

// Host-only signed screen-area control; no assumption about GXM viewport winding.
std::string preview_cull = "none";
bool preview_owners = false;

struct Options {
    std::string packages = "../amr-data/packages";
    std::string scene = "../amr-data/vita-scene";
    std::string preview = "../amr-data/scene-preview";
    std::string textures = "../amr-data/vita-textures";
    std::string alice_textures = "../amr-data/vita-skel/textures";
    std::vector<std::string> levels;  // empty -> the Chapter1_L1 pair
    std::string scene_name = "Chapter1_L1";
    std::string census;  // optional per-section CSV
    std::string source_map; // optional exact triangle-to-sublevel provenance
    int views = 3;
    int width = 640;
    int height = 360;
    bool obj = true;
    bool render = true;
    bool bake_irradiance = false;
    int irradiance_samples = 2;
    int irradiance_divisor = 1;
    bool limit_probes = false;
    float probe_min[3]{}, probe_max[3]{};
    std::string lightmap_format = "rgb9e5";
    std::string preview_textures, preview_lightmap_encoding;
    std::string irradiance_textures;
    bool lighting_reference = false; // integrated BN, before cost optimization
    bool lighting_reference_batch = false; // isolate batching error
    bool lighting_before = false; // reproduce the pre-BN Vita shader, not old preview shading
    // Before/after control: draw the placed actors at full tint (the 1b0d4e9
    // device state) instead of applying the baked-irradiance probe light.
    bool character_unlit = false;
    // Faithful scene grade of the PostProcessVolume covering this level
    // (src/core/post_grade.h); --grade-before reproduces the ungraded control.
    std::string grade_mode = "fragment";
    float display_gamma = 2.2f;
    bool grade_before = false;
    // Optional extra view: the camera of a hardware capture, in world units
    // and degrees, so a host preview can be compared with a console frame.
    bool camera = false;
    float cam_eye[3] = {0, 0, 0};
    float cam_yaw = 0, cam_pitch = 0, cam_hfov = 70;
    std::string cam_name = "camera";
    // Optional skeletal actors the level package holds but the .vsc does not:
    // their converted VSK1/VAN1 files and npc.manifest (amr_npc --convert).
    std::string npc_dir;
    float npc_time = -1.0f;  // <0: each actor's manifest phase
    // Engine.Terrain actors (one composited draw each) and the cooked
    // FMaterialResource texture table for materials the expression rule
    // cannot resolve. Both default on; the switches reproduce older cooks.
    bool terrain = true;
    bool ps3 = false;
    bool material_recovery = true;
};

bool file_exists(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

std::string texture_path(const Options& opt, const std::string& name) {
    const std::string a = opt.textures + "/" + name + ".vtex";
    if (file_exists(a)) return a;
    const std::string b = opt.alice_textures + "/" + name + ".vtex";
    if (file_exists(b)) return b;
    return std::string();
}

// The three materials whose cooked shader is not represented by the diffuse
// picker draw as pale/white quads or thin light-shaft lines. They are omitted
// from the Vita scene rather than drawn with the wrong opacity.
bool skip_material(const std::string& name) {
    return name == "Transparence_Mat" || name == "IntLampFrie_Mat" ||
           name == "LightBeam_Window_Rain_Mat_INST" || name == "MirrorA_RXX_Mat_INST";
}

bool class_named(const Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const Name want = names().make(name);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}

Property* find_prop(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

bool prop_bool(Object* o, const char* name, bool def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return def;
    return bool_get(p, o->props + p->offset);
}

float prop_float(Object* o, const char* name, float def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return def;
    float v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

Vec3 prop_vec(Object* o, const char* name, const Vec3& def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Struct || p->size() < 12 || !o->props) return def;
    const uint8_t* v = o->props + p->offset;
    Vec3 r;
    std::memcpy(&r.x, v, 4);
    std::memcpy(&r.y, v + 4, 4);
    std::memcpy(&r.z, v + 8, 4);
    return r;
}

Rot3 prop_rot(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    Rot3 r{0, 0, 0};
    if (!p || p->pk != PropKind::Struct || p->size() < 12 || !o->props) return r;
    const uint8_t* v = o->props + p->offset;
    std::memcpy(&r.pitch, v, 4);
    std::memcpy(&r.yaw, v + 4, 4);
    std::memcpy(&r.roll, v + 8, 4);
    return r;
}

Object* prop_object(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component) || !o->props)
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

ScriptArray* prop_array(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return nullptr;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset);
}

inline Vec3 v3(float x, float y, float z) { return Vec3{x, y, z}; }
inline Vec3 add(const Vec3& a, const Vec3& b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline Vec3 sub(const Vec3& a, const Vec3& b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline Vec3 mul(const Vec3& a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
inline float length(const Vec3& a) { return std::sqrt(dot(a, a)); }
inline Vec3 normalize(const Vec3& a) {
    const float l = length(a);
    return l > 1e-9f ? mul(a, 1.0f / l) : v3(0, 0, 1);
}

Vec3 transform_point(const float* m, const Vec3& scale, const Vec3& p) {
    const float x = p.x * scale.x, y = p.y * scale.y, z = p.z * scale.z;
    return v3(x * m[0] + y * m[4] + z * m[8] + m[12],
              x * m[1] + y * m[5] + z * m[9] + m[13],
              x * m[2] + y * m[6] + z * m[10] + m[14]);
}

// Determinant of the exact linear transform used by transform_point, including
// component/actor scale outside the collection matrix. Reflections reverse faces.
float mesh_transform_determinant(const float* m, const Vec3& scale) {
    return (m[0] * (m[5]*m[10] - m[9]*m[6])
          - m[4] * (m[1]*m[10] - m[9]*m[2])
          + m[8] * (m[1]*m[6] - m[5]*m[2])) * scale.x * scale.y * scale.z;
}

Vec3 transform_normal(const float* m, const Vec3& n) {
    return normalize(v3(n.x * m[0] + n.y * m[4] + n.z * m[8],
                        n.x * m[1] + n.y * m[5] + n.z * m[9],
                        n.x * m[2] + n.y * m[6] + n.z * m[10]));
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// --- scene representation --------------------------------------------------
struct SceneMaterial {
    std::string name;
    std::string texture;  // .vtex base name, empty for none
    bool two_sided = false;
    bool masked = false;
    bool translucent = false;
    bool additive = false;
    bool modulate = false;
};

struct SceneLightmap {
    std::string name;
    std::string texture;             // NormalizedAverageColor, .vtex base
    std::string directional_texture; // DirectionalMaxComponent, .vtex base
    float color_scale[3] = {1, 1, 1};
    float directional_scale[3] = {1, 1, 1};
    float uv_scale[2] = {1, 1};
    float uv_bias[2] = {0, 0};
    bool directional = false;
    bool irradiance = false;
};

struct SceneDraw {
    int32_t binding = -1;
    uint32_t first_index = 0;
    uint32_t index_count = 0;
    uint32_t first_vertex = 0;
    uint32_t vertex_count = 0;
    int32_t material = -1;
    int32_t lightmap = -1;
    uint32_t source = 0;  // 0 static mesh, 1 BSP
    std::string label;    // debug only
};

struct Slot {
    int32_t binding = -1;
    std::string key;
    std::string name;
    std::string texture;
    bool two_sided = false;
    bool masked = false;
    bool translucent = false;
    bool additive = false;
    bool modulate = false;
    int32_t lightmap = -1;
    std::vector<RenderVertex> verts;
    std::vector<uint16_t> idx;
    std::vector<std::string> levels;
    int material_id = -1;
    uint32_t source = 0;
};

struct Scene {
    std::vector<SceneBinding> bindings;
    std::vector<RenderVertex> vertices;  // world space, for export/render
    // Per-vertex character light (Alice and the placed skeletal actors) from the
    // baked-irradiance probes; empty for a level-only scene. Parallel to
    // `vertices`; the preview multiplies it in the same transfer the Vita does.
    std::vector<Vec3> vertex_light;
    std::vector<uint16_t> indices;       // local to each draw's first_vertex
    std::vector<std::string> levels; // one source sublevel per triangle
    std::vector<SceneDraw> draws;
    std::vector<SceneMaterial> materials;
    std::vector<SceneLightmap> lightmaps;
    std::vector<std::string> textures;
    std::map<std::string, int> lightmap_keys;
    Vec3 bmin{1e30f, 1e30f, 1e30f};
    Vec3 bmax{-1e30f, -1e30f, -1e30f};
    size_t bytes = 0;
    bool irradiance = false;
};

struct Stats {
    int meshes_loaded = 0;
    int meshes_failed = 0;
    int instances = 0;
    int instances_missing = 0;
    int sections = 0;
    int sections_no_material = 0;
    int sections_drawn = 0;
    int sections_resolved = 0;
    int bsp_node_draws = 0;
    int bsp_node_draws_resolved = 0;
    int bsp_triangles_resolved = 0;
    int bsp_models = 0;
    int bsp_triangles = 0;
    int bsp_nodes = 0;
    int bsp_surfaces = 0;
    int bsp_draws = 0;
    int bsp_lightmapped_draws = 0;
    int bsp_lightmapped_triangles = 0;
    int model_components = 0;
    int materials_unique = 0;
    int materials_resolved = 0;
    int texture_files_missing = 0;
    int lightmapped_components = 0;
    int lightmap_components_missing = 0;
    int lightmaps = 0;
    int lightmapped_draws = 0;
    // Unlit draws bind the neutral white irradiance, so their brightness does
    // not follow the cooked light: the corridor step in REPORT-CT is one of
    // them. Record what they are, not just how many.
    std::map<std::string, int> unlit_draws;  // "kind material" -> triangles
    std::map<std::string, int> failures;
    std::vector<std::string> notes;
};

void note(Stats* st, const std::string& s) {
    for (const std::string& n : st->notes)
        if (n == s) return;
    st->notes.push_back(s);
}

void grow_bounds(Scene* scene, const Vec3& p) {
    scene->bmin.x = std::min(scene->bmin.x, p.x);
    scene->bmin.y = std::min(scene->bmin.y, p.y);
    scene->bmin.z = std::min(scene->bmin.z, p.z);
    scene->bmax.x = std::max(scene->bmax.x, p.x);
    scene->bmax.y = std::max(scene->bmax.y, p.y);
    scene->bmax.z = std::max(scene->bmax.z, p.z);
}

// --- census: one row per drawn section, before batching --------------------
struct Box3 {
    Vec3 min{1e30f, 1e30f, 1e30f};
    Vec3 max{-1e30f, -1e30f, -1e30f};
    bool empty() const { return min.x > max.x; }
};

void box_grow(Box3* b, const Vec3& p) {
    b->min.x = std::min(b->min.x, p.x);
    b->min.y = std::min(b->min.y, p.y);
    b->min.z = std::min(b->min.z, p.z);
    b->max.x = std::max(b->max.x, p.x);
    b->max.y = std::max(b->max.y, p.y);
    b->max.z = std::max(b->max.z, p.z);
}

Box3 mesh_section_bounds(const RenderMesh& mesh, const RenderSection& section,
                         const float* matrix, const Vec3& scale) {
    Box3 box;
    const uint32_t first = section.first_index;
    const uint32_t count =
        std::min<uint32_t>(section.index_count, uint32_t(mesh.indices.size() - first));
    for (uint32_t i = 0; i + 2 < count; i += 3)
        for (int k = 0; k < 3; ++k) {
            const uint32_t vi = mesh.indices[first + i + k];
            if (vi < mesh.vertices.size())
                box_grow(&box, transform_point(matrix, scale, mesh.vertices[vi].pos));
        }
    return box;
}

Box3 bsp_draw_bounds(const BspMesh& mesh, const BspDraw& draw) {
    Box3 box;
    const uint32_t count =
        std::min<uint32_t>(draw.index_count, uint32_t(mesh.indices.size() - draw.first_index));
    for (uint32_t i = draw.first_index; i + 2 < draw.first_index + count; i += 3)
        for (int k = 0; k < 3; ++k) {
            const uint32_t vi = mesh.indices[i + k];
            if (vi < mesh.vertices.size()) box_grow(&box, mesh.vertices[vi].pos);
        }
    return box;
}

const char* blend_name(MaterialBlend blend) {
    switch (blend) {
        case MaterialBlend::Masked: return "masked";
        case MaterialBlend::Translucent: return "translucent";
        case MaterialBlend::Additive: return "additive";
        case MaterialBlend::Modulate: return "modulate";
        default: return "opaque";
    }
}

void census_row(std::FILE* f, const char* level, const std::string& owner,
                const std::string& component, const char* source, const MaterialInfo& info,
                const std::string& texture, int32_t slot, const Box3& box, uint32_t tris,
                float cull, float determinant = 1.f) {
    if (!f) return;
    std::fprintf(f,
                 "%s,%s,%s,%s,%s,%s,%s,%d,%u,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%.1f,%.9g\n",
                 level, owner.c_str(), component.c_str(), source, info.name.c_str(),
                 texture.c_str(), blend_name(info.blend), info.two_sided ? 1 : 0, tris,
                 box.empty() ? 0.0 : double(box.min.x), box.empty() ? 0.0 : double(box.min.y),
                 box.empty() ? 0.0 : double(box.min.z), box.empty() ? 0.0 : double(box.max.x),
                 box.empty() ? 0.0 : double(box.max.y), box.empty() ? 0.0 : double(box.max.z),
                 slot, double(cull), double(determinant));
}

struct SlotTable {
    std::map<std::string, size_t> map;
    std::vector<Slot> slots;
};

Slot& get_slot(SlotTable* table, Scene* scene, const MaterialInfo& info,
               const std::string& texture, const std::string& name, uint32_t source,
               int32_t lightmap = -1, int32_t binding = -1) {
    std::string key = texture.empty() ? ("none:" + name) : texture;
    key += info.two_sided ? "|2" : "|1";
    key += "|" + std::to_string(int(info.blend));
    key += source ? "|bsp" : "|mesh";
    key += "|lm" + std::to_string(lightmap);
    key += "|binding" + std::to_string(binding);
    auto it = table->map.find(key);
    if (it != table->map.end()) return table->slots[it->second];
    Slot s;
    s.binding = binding;
    s.key = key;
    s.name = name;
    s.texture = texture;
    const uint32_t flags = host::scene_material_flags(info.blend, info.two_sided);
    s.two_sided = flags & vita::kMaterialTwoSided;
    s.masked = flags & vita::kMaterialMasked;
    s.translucent = flags & vita::kMaterialTranslucent;
    s.additive = flags & vita::kMaterialAdditive;
    s.modulate = flags & vita::kMaterialModulate;
    s.lightmap = lightmap;
    s.material_id = int(table->slots.size());
    s.source = source;
    SceneMaterial m;
    m.name = name;
    m.texture = texture;
    m.two_sided = s.two_sided;
    m.masked = s.masked;
    m.translucent = s.translucent;
    m.additive = s.additive;
    m.modulate = s.modulate;
    scene->materials.push_back(m);
    table->slots.push_back(std::move(s));
    table->map[key] = table->slots.size() - 1;
    return table->slots.back();
}

void flush_slot(Slot* slot, Scene* scene) {
    if (slot->idx.empty()) return;
    if (slot->verts.size() > 65535) {
        std::fprintf(stderr, "internal: slot %s has %zu vertices\n", slot->key.c_str(),
                     slot->verts.size());
        return;
    }
    SceneDraw d;
    d.first_index = uint32_t(scene->indices.size());
    d.first_vertex = uint32_t(scene->vertices.size());
    d.vertex_count = uint32_t(slot->verts.size());
    d.index_count = uint32_t(slot->idx.size());
    d.material = slot->material_id;
    d.lightmap = slot->lightmap;
    d.source = slot->source;
    d.label = slot->name;
    d.binding = slot->binding;
    scene->indices.insert(scene->indices.end(), slot->idx.begin(), slot->idx.end());
    scene->levels.insert(scene->levels.end(), slot->levels.begin(), slot->levels.end());
    scene->vertices.insert(scene->vertices.end(), slot->verts.begin(), slot->verts.end());
    for (const RenderVertex& v : slot->verts) grow_bounds(scene, v.pos);
    scene->draws.push_back(std::move(d));
    slot->verts.clear();
    slot->idx.clear();
    slot->levels.clear();
}

bool add_mesh_section(Slot* slot, Scene* scene, const RenderMesh& mesh,
                      const RenderSection& section, const float* matrix, const Vec3& scale,
                      uint32_t source, const LightMapBinding* lightmap,
                      const float uv_scale[2] = nullptr, const std::string& level = "") {
    if (section.index_count < 3 || section.first_index >= mesh.indices.size()) return true;
    const uint32_t first = section.first_index;
    const uint32_t count = std::min<uint32_t>(section.index_count,
                                              uint32_t(mesh.indices.size() - first));
    // mesh.vertices.size() is an upper bound on this section's unique vertices.
    if (slot->verts.size() + mesh.vertices.size() > 65535) flush_slot(slot, scene);
    if (mesh.vertices.size() > 65535) return false;
    const bool mirrored = mesh_transform_determinant(matrix, scale) < 0.f;
    std::vector<int32_t> remap(mesh.vertices.size(), -1);
    for (uint32_t i = 0; i + 2 < count; i += 3) {
        const uint32_t tri[3] = {mesh.indices[first + i], mesh.indices[first + i + 1],
                                 mesh.indices[first + i + 2]};
        for (int k = 0; k < 3; ++k) {
            const uint32_t vi = tri[k];
            if (vi >= mesh.vertices.size()) return false;
            if (remap[vi] < 0) {
                RenderVertex v = mesh.vertices[vi];
                v.pos = transform_point(matrix, scale, v.pos);
                // A cooked material graph tiles its diffuse coordinate; the
                // mesh's UV0 is the untransformed source coordinate.
                if (uv_scale) {
                    v.u *= uv_scale[0];
                    v.v *= uv_scale[1];
                }
                v.normal = transform_normal(matrix, v.normal);
                v.tangent = transform_normal(matrix, v.tangent);
                if (lightmap) {
                    // Bake the cooked lightmap affine transform into the second
                    // UV; the Vita light pass samples the atlas directly.
                    const float u = v.u2 * lightmap->uv_scale[0] + lightmap->uv_bias[0];
                    const float w = v.v2 * lightmap->uv_scale[1] + lightmap->uv_bias[1];
                    v.u2 = u;
                    v.v2 = w;
                }
                remap[vi] = int32_t(slot->verts.size());
                slot->verts.push_back(v);
            }
            slot->idx.push_back(uint16_t(remap[vi]));
        }
        // Preserve vertex order/UVs and batch identity; only reverse the face.
        if (mirrored) std::swap(slot->idx[slot->idx.size()-2], slot->idx.back());
        slot->levels.push_back(level);
    }
    return true;
}

bool add_bsp_draw(Slot* slot, Scene* scene, const BspMesh& mesh, const BspDraw& draw,
                  uint32_t source, const float uv_scale[2], const BspNodeLightmap* lightmap, const std::string& level = "") {
    if (draw.index_count < 3 || draw.first_index >= mesh.indices.size()) return true;
    const uint32_t count = std::min<uint32_t>(draw.index_count,
                                              uint32_t(mesh.indices.size() - draw.first_index));
    if (slot->verts.size() + mesh.vertices.size() > 65535) flush_slot(slot, scene);
    std::vector<int32_t> remap(mesh.vertices.size(), -1);
    for (uint32_t i = draw.first_index; i + 2 < draw.first_index + count; i += 3) {
        for (int k = 0; k < 3; ++k) {
            const uint32_t vi = mesh.indices[i + k];
            if (vi >= mesh.vertices.size()) return false;
            if (remap[vi] < 0) {
                remap[vi] = int32_t(slot->verts.size());
                RenderVertex v = mesh.vertices[vi];
                // The cooked BSP vector is a world projection; the material's
                // coordinate tiling is the missing factor (docs/SCENE.md).
                v.u *= uv_scale[0];
                v.v *= uv_scale[1];
                if (lightmap) {
                    // The cooked FVert coordinate is the surface group's
                    // lightmap UV; the element's CoordinateScale/Bias maps it
                    // into the packed page, exactly like a mesh component's UV2.
                    const float u = v.u2 * lightmap->uv_scale[0] + lightmap->uv_bias[0];
                    const float w = v.v2 * lightmap->uv_scale[1] + lightmap->uv_bias[1];
                    v.u2 = u;
                    v.v2 = w;
                } else {
                    v.u2 = 0.0f;
                    v.v2 = 0.0f;
                }
                slot->verts.push_back(v);
            }
            slot->idx.push_back(uint16_t(remap[vi]));
        }
        // load_bsp builds a fan aligned with the BSP plane normal. Cooked
        // static meshes use the opposite face order; normalize the BSP here,
        // leaving the shared collision loader and vertex/UV payload unchanged.
        std::swap(slot->idx[slot->idx.size()-2], slot->idx.back());
        slot->levels.push_back(level);
    }
    return true;
}

// --- simple PNG writer -----------------------------------------------------
uint32_t crc32(const uint8_t* data, size_t n) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return crc ^ 0xFFFFFFFFu;
}

uint32_t adler32(const uint8_t* data, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

void put_be32(std::vector<uint8_t>* v, uint32_t x) {
    v->push_back(uint8_t(x >> 24));
    v->push_back(uint8_t(x >> 16));
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x));
}

void png_chunk(std::vector<uint8_t>* out, const char* type, const std::vector<uint8_t>& data) {
    put_be32(out, uint32_t(data.size()));
    const size_t start = out->size();
    out->insert(out->end(), type, type + 4);
    out->insert(out->end(), data.begin(), data.end());
    put_be32(out, crc32(out->data() + start, out->size() - start));
}

bool write_png(const std::string& path, const uint8_t* rgba, int width, int height) {
    if (width <= 0 || height <= 0 || !rgba) return false;
    std::vector<uint8_t> raw;
    raw.reserve(size_t(height) * (1 + size_t(width) * 4));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);
        const uint8_t* row = rgba + size_t(y) * size_t(width) * 4;
        raw.insert(raw.end(), row, row + size_t(width) * 4);
    }
    std::vector<uint8_t> zlib;
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + n == raw.size();
        zlib.push_back(last ? 1 : 0);
        zlib.push_back(uint8_t(n & 0xFF));
        zlib.push_back(uint8_t(n >> 8));
        zlib.push_back(uint8_t((~n) & 0xFF));
        zlib.push_back(uint8_t((~n) >> 8));
        zlib.insert(zlib.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
    }
    put_be32(&zlib, adler32(raw.data(), raw.size()));
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    put_be32(&ihdr, uint32_t(width));
    put_be32(&ihdr, uint32_t(height));
    ihdr.push_back(8);
    ihdr.push_back(6);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    png_chunk(&png, "IHDR", ihdr);
    png_chunk(&png, "IDAT", zlib);
    png_chunk(&png, "IEND", {});
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t wrote = std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    return wrote == png.size();
}

// --- scene file ------------------------------------------------------------
void put_u16le(std::vector<uint8_t>* v, uint16_t x) {
    v->push_back(uint8_t(x));
    v->push_back(uint8_t(x >> 8));
}
void put_u32le(std::vector<uint8_t>* v, uint32_t x) {
    v->push_back(uint8_t(x));
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x >> 16));
    v->push_back(uint8_t(x >> 24));
}
void put_f32le(std::vector<uint8_t>* v, float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    put_u32le(v, u);
}
void put_string(std::vector<uint8_t>* strings, const std::string& s, uint32_t* offset) {
    *offset = uint32_t(strings->size());
    strings->insert(strings->end(), s.begin(), s.end());
    strings->push_back(0);
}

void pack_vertex(std::vector<uint8_t>* out, const RenderVertex& v) {
    put_f32le(out, v.pos.x);
    put_f32le(out, v.pos.y);
    put_f32le(out, v.pos.z);
    put_u16le(out, float_to_half(v.u));
    put_u16le(out, float_to_half(v.v));
    uint8_t n[4];
    encode_packed_normal(normalize(v.normal), n);  // n[3]=x, n[2]=y, n[1]=z
    out->push_back(n[3]);
    out->push_back(n[2]);
    out->push_back(n[1]);
    out->push_back(0);
    put_u16le(out, float_to_half(v.u2));
    put_u16le(out, float_to_half(v.v2));
}

bool write_scene_file(Scene* scene, const std::string& path, std::string* error) {
    // Texture table: unique names, sorted. Lightmap colour and directional
    // textures join the same table so the Vita renderer binds them like any
    // other texture.
    std::vector<std::string> textures;
    for (const SceneMaterial& m : scene->materials)
        if (!m.texture.empty()) textures.push_back(m.texture);
    for (const SceneLightmap& lm : scene->lightmaps) {
        if (!lm.texture.empty()) textures.push_back(lm.texture);
        if (!lm.directional_texture.empty()) textures.push_back(lm.directional_texture);
    }
    std::sort(textures.begin(), textures.end());
    textures.erase(std::unique(textures.begin(), textures.end()), textures.end());
    scene->textures = textures;
    std::map<std::string, int> texture_index;
    for (size_t i = 0; i < textures.size(); ++i) texture_index[textures[i]] = int(i);

    // Draw order: texture, then flags, then source.
    std::stable_sort(scene->draws.begin(), scene->draws.end(),
                     [&](const SceneDraw& a, const SceneDraw& b) {
                         auto ta = a.material >= 0 ? texture_index[scene->materials[size_t(a.material)].texture] : -1;
                         auto tb = b.material >= 0 ? texture_index[scene->materials[size_t(b.material)].texture] : -1;
                         if (ta != tb) return ta < tb;
                         if (a.material != b.material) return a.material < b.material;
                         return a.first_index < b.first_index;
                     });

    std::vector<uint8_t> vertex_data;
    vertex_data.reserve(scene->vertices.size() * 24);
    for (const RenderVertex& v : scene->vertices) pack_vertex(&vertex_data, v);
    std::vector<uint8_t> index_data;
    index_data.reserve(scene->indices.size() * 2);
    for (uint16_t i : scene->indices) put_u16le(&index_data, i);

    std::vector<uint8_t> draw_data;
    for (const SceneDraw& d : scene->draws) {
        put_u32le(&draw_data, d.first_index);
        put_u32le(&draw_data, d.index_count);
        put_u32le(&draw_data, d.first_vertex);
        put_u32le(&draw_data, d.vertex_count);
        put_u32le(&draw_data, uint32_t(d.material));
        put_u32le(&draw_data, d.source == 1 ? 1u : 0u);
        put_u32le(&draw_data, uint32_t(int32_t(d.lightmap)));
        put_u32le(&draw_data, uint32_t(d.binding + 1));
    }

    std::vector<uint8_t> strings;
    std::vector<uint8_t> material_data;
    for (const SceneMaterial& m : scene->materials) {
        uint32_t name_off = 0;
        put_string(&strings, m.name, &name_off);
        const int ti = m.texture.empty() ? -1 : texture_index[m.texture];
        uint32_t flags = 0;
        if (m.two_sided) flags |= vita::kMaterialTwoSided;
        if (m.masked) flags |= vita::kMaterialMasked;
        if (m.translucent) flags |= vita::kMaterialTranslucent;
        if (m.additive) flags |= vita::kMaterialAdditive;
        if (m.modulate) flags |= vita::kMaterialModulate;
        put_u32le(&material_data, uint32_t(int32_t(ti)));
        put_u32le(&material_data, flags);
        put_u32le(&material_data, name_off);
        put_u32le(&material_data, 0);
        put_u32le(&material_data, 0);
        put_u32le(&material_data, 0);
    }
    std::vector<uint8_t> lightmap_data;
    for (const SceneLightmap& lm : scene->lightmaps) {
        uint32_t name_off = 0;
        put_string(&strings, lm.name, &name_off);
        const int ti = lm.texture.empty() ? -1 : texture_index[lm.texture];
        const int di =
            lm.directional_texture.empty() ? -1 : texture_index[lm.directional_texture];
        put_u32le(&lightmap_data, uint32_t(int32_t(ti)));
        put_u32le(&lightmap_data, uint32_t(int32_t(di)));
        for (int k = 0; k < 3; ++k) put_f32le(&lightmap_data, lm.color_scale[k]);
        for (int k = 0; k < 3; ++k) put_f32le(&lightmap_data, lm.directional_scale[k]);
        put_f32le(&lightmap_data, lm.uv_scale[0]);
        put_f32le(&lightmap_data, lm.uv_scale[1]);
        put_f32le(&lightmap_data, lm.uv_bias[0]);
        put_f32le(&lightmap_data, lm.uv_bias[1]);
        put_u32le(&lightmap_data, (lm.directional ? 1u : 0u) | (lm.irradiance ? 2u : 0u));
        put_u32le(&lightmap_data, name_off);
    }
    std::vector<uint8_t> texture_data;
    for (const std::string& t : textures) {
        std::string file = t + ".vtex";
        uint32_t off = 0;
        put_string(&strings, file, &off);
        put_u32le(&texture_data, off);
    }

    std::vector<uint8_t> binding_data;
    put_u32le(&binding_data, uint32_t(scene->bindings.size()));
    for (const auto& b : scene->bindings) {
        for (const auto* text : {&b.actor, &b.component, &b.level}) {
            uint32_t off; put_string(&strings, *text, &off); put_u32le(&binding_data, off);
        }
        for (float f : b.baked_actor) put_f32le(&binding_data, f);
    }
    const uint32_t header_size = 96;
    const uint32_t align = 4;
    auto align_up = [&](uint32_t x) { return (x + align - 1) / align * align; };
    const uint32_t off_vertices = header_size;
    const uint32_t off_indices = align_up(off_vertices + uint32_t(vertex_data.size()));
    const uint32_t off_draws = align_up(off_indices + uint32_t(index_data.size()));
    const uint32_t off_materials = align_up(off_draws + uint32_t(draw_data.size()));
    const uint32_t off_textures = align_up(off_materials + uint32_t(material_data.size()));
    const uint32_t off_lightmaps = align_up(off_textures + uint32_t(texture_data.size()));
    const uint32_t off_bindings = align_up(off_lightmaps + uint32_t(lightmap_data.size()));
    const uint32_t off_strings = align_up(off_bindings + uint32_t(binding_data.size()));
    const uint32_t total = align_up(off_strings + uint32_t(strings.size()));

    std::vector<uint8_t> file;
    file.reserve(total);
    file.push_back('V');
    file.push_back('S');
    file.push_back('C');
    file.push_back('1');
    put_u16le(&file, 3);       // version
    put_u16le(&file, uint16_t(header_size));
    put_u32le(&file, 1u | 2u | 4u | (scene->irradiance ? 8u : 0u));  // 16-bit local indices, Z up, baked transforms
    put_u32le(&file, uint32_t(scene->vertices.size()));
    put_u32le(&file, uint32_t(scene->indices.size()));
    put_u32le(&file, uint32_t(scene->draws.size()));
    put_u32le(&file, uint32_t(scene->materials.size()));
    put_u32le(&file, uint32_t(textures.size()));
    put_f32le(&file, scene->bmin.x);
    put_f32le(&file, scene->bmin.y);
    put_f32le(&file, scene->bmin.z);
    put_f32le(&file, scene->bmax.x);
    put_f32le(&file, scene->bmax.y);
    put_f32le(&file, scene->bmax.z);
    put_u32le(&file, off_vertices);
    put_u32le(&file, off_indices);
    put_u32le(&file, off_draws);
    put_u32le(&file, off_materials);
    put_u32le(&file, off_textures);
    put_u32le(&file, off_strings);
    put_u32le(&file, uint32_t(strings.size()));
    put_u32le(&file, uint32_t(scene->lightmaps.size()));
    put_u32le(&file, off_lightmaps);
    put_u32le(&file, off_bindings);
    if (file.size() < header_size) file.resize(header_size, 0);
    auto append_padded = [&](const std::vector<uint8_t>& data, uint32_t off) {
        file.resize(off, 0);
        file.insert(file.end(), data.begin(), data.end());
    };
    append_padded(vertex_data, off_vertices);
    append_padded(index_data, off_indices);
    append_padded(draw_data, off_draws);
    append_padded(material_data, off_materials);
    append_padded(texture_data, off_textures);
    append_padded(lightmap_data, off_lightmaps);
    append_padded(binding_data, off_bindings);
    append_padded(strings, off_strings);
    file.resize(total, 0);
    scene->bytes = file.size();
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    const size_t wrote = std::fwrite(file.data(), 1, file.size(), f);
    std::fclose(f);
    if (wrote != file.size()) {
        if (error) *error = "short write to " + path;
        return false;
    }
    return true;
}

// --- OBJ / MTL -------------------------------------------------------------
std::string sanitize(const std::string& s) {
    std::string r;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') r.push_back('_');
        else r.push_back(c);
    }
    return r;
}

bool export_obj(const Scene& scene, const std::string& dir, const std::string& tex_dir,
                int* textures_written, std::string* error) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::create_directories(dir + "/textures", ec);
    // Texture PNGs for the materials that have one.
    std::vector<int> texture_ok(scene.textures.size(), 0);
    for (size_t t = 0; t < scene.textures.size(); ++t) {
        const std::string vtex = tex_dir + "/" + scene.textures[t] + ".vtex";
        const std::string png = dir + "/textures/" + sanitize(scene.textures[t]) + ".png";
        std::string err;
        TextureData tex;
        if (!read_vita_texture(vtex, &tex, &err) || tex.mips.empty()) continue;
        std::vector<uint8_t> rgba;
        if (!decode_texture_mip(tex.mips[0], tex.format, &rgba, &err)) continue;
        if (!write_png(png, rgba.data(), tex.mips[0].width, tex.mips[0].height)) continue;
        texture_ok[t] = 1;
        ++*textures_written;
    }
    std::vector<int> mat_texture(scene.materials.size(), -1);
    for (size_t m = 0; m < scene.materials.size(); ++m) {
        for (size_t t = 0; t < scene.textures.size(); ++t)
            if (scene.textures[t] == scene.materials[m].texture) mat_texture[m] = int(t);
    }
    std::FILE* mtl = std::fopen((dir + "/scene.mtl").c_str(), "wb");
    if (!mtl) {
        if (error) *error = "cannot write scene.mtl";
        return false;
    }
    std::fprintf(mtl, "# amr_meshes materials\n");
    for (size_t m = 0; m < scene.materials.size(); ++m) {
        const SceneMaterial& sm = scene.materials[m];
        std::fprintf(mtl, "\nnewmtl M%zu_%s\nKd 1 1 1\nKa 0 0 0\nKs 0 0 0\n",
                     m, sanitize(sm.name).c_str());
        if (mat_texture[m] >= 0 && texture_ok[size_t(mat_texture[m])])
            std::fprintf(mtl, "map_Kd textures/%s.png\n",
                         sanitize(scene.textures[size_t(mat_texture[m])]).c_str());
    }
    std::fclose(mtl);
    std::FILE* f = std::fopen((dir + "/scene.obj").c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write scene.obj";
        return false;
    }
    std::fprintf(f, "# amr_meshes level scene, %zu vertices, %zu draws\n",
                 scene.vertices.size(), scene.draws.size());
    std::fprintf(f, "mtllib scene.mtl\n");
    for (const RenderVertex& v : scene.vertices)
        std::fprintf(f, "v %.3f %.3f %.3f\n", double(v.pos.x), double(v.pos.y), double(v.pos.z));
    for (const RenderVertex& v : scene.vertices)
        std::fprintf(f, "vt %.6f %.6f\n", double(v.u), double(1.0f - v.v));
    for (const RenderVertex& v : scene.vertices) {
        const Vec3 n = normalize(v.normal);
        std::fprintf(f, "vn %.5f %.5f %.5f\n", double(n.x), double(n.y), double(n.z));
    }
    for (size_t d = 0; d < scene.draws.size(); ++d) {
        const SceneDraw& draw = scene.draws[d];
        std::fprintf(f, "g draw%zu_%s\n", d, sanitize(draw.label).c_str());
        if (draw.material >= 0)
            std::fprintf(f, "usemtl M%d_%s\n", draw.material,
                         sanitize(scene.materials[size_t(draw.material)].name).c_str());
        for (uint32_t i = 0; i + 2 < draw.index_count; i += 3) {
            uint32_t idx[3];
            for (int k = 0; k < 3; ++k)
                idx[k] = draw.first_vertex + scene.indices[draw.first_index + i + uint32_t(k)] + 1;
            std::fprintf(f, "f %u/%u/%u %u/%u/%u %u/%u/%u\n", idx[0], idx[0], idx[0], idx[1],
                         idx[1], idx[1], idx[2], idx[2], idx[2]);
        }
    }
    std::fclose(f);
    return true;
}

// --- skeletal actors from the level package (amr_npc --convert) -------------
// The MAT children live in a streamed package that the .vsc bake skips (it has
// no BSP or static mesh collections). They are appended here as world-space
// draws from the same VSK1/VAN1 files and the same CPU skinning the Vita runs,
// so the preview shows what the Vita would draw.
struct NpcEntry {
    std::string vsk;
    std::string van;
    float phase = 0.0f;
    float rate = 1.0f;
    float scale = 1.0f;
    float x = 0, y = 0, z = 0;
    int yaw = 0;
    std::string actor;
    std::string mesh;
};

std::vector<NpcEntry> read_npc_manifest(const std::string& dir, std::string* error) {
    std::vector<NpcEntry> out;
    const std::string path = dir + "/npc.manifest";
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        *error = "cannot read " + path;
        return out;
    }
    char line[1024];
    while (std::fgets(line, sizeof line, f)) {
        std::string text(line);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        if (text.empty() || text[0] == '#') continue;
        std::vector<std::string> f2;
        size_t at = 0;
        while (at <= text.size()) {
            const size_t bar = text.find('|', at);
            f2.push_back(text.substr(at, bar == std::string::npos ? std::string::npos : bar - at));
            if (bar == std::string::npos) break;
            at = bar + 1;
        }
        if (f2.size() < 12 || f2[0] != "npc") continue;
        NpcEntry e;
        e.vsk = f2[1];
        e.van = f2[2];
        e.phase = std::stof(f2[3]);
        e.rate = std::stof(f2[4]);
        e.scale = std::stof(f2[5]);
        e.x = std::stof(f2[6]);
        e.y = std::stof(f2[7]);
        e.z = std::stof(f2[8]);
        e.yaw = std::stoi(f2[9]);
        e.actor = f2[10];
        e.mesh = f2[11];
        out.push_back(std::move(e));
    }
    std::fclose(f);
    if (out.empty()) *error = "no npc rows in " + path;
    return out;
}

// `probes` is the baked-irradiance grid written next to the irradiance atlas
// (null when this run has no bake): it gives each actor the ambient colour and
// dominant direction the Vita's character shader receives as uniforms.
size_t append_npc_scene(Scene* scene, const std::string& dir, float forced_time,
                        const vita::LightProbeGrid* probes, bool unlit) {
    std::string err;
    const std::vector<NpcEntry> entries = read_npc_manifest(dir, &err);
    if (entries.empty()) {
        std::printf("npc: %s\n", err.c_str());
        return 0;
    }
    std::map<std::string, vita::AliceMesh> meshes;
    std::map<std::string, vita::AliceAnim> anims;
    std::map<std::string, int> texture_slot;
    // The light is parallel to `vertices`: the level's own vertices are lit by
    // their lightmap and must stay neutral here.
    if (scene->vertex_light.size() < scene->vertices.size())
        scene->vertex_light.resize(scene->vertices.size(), Vec3{1, 1, 1});
    size_t draws = 0, verts = 0, tris = 0, actors = 0;
    for (const NpcEntry& e : entries) {
        auto cached = meshes.find(e.vsk);
        if (cached == meshes.end()) {
            vita::AliceMesh mesh;
            std::string merr;
            if (!vita::load_alice_mesh(dir + "/" + e.vsk, &mesh, &merr)) {
                std::printf("npc: %s: %s\n", e.vsk.c_str(), merr.c_str());
                continue;
            }
            cached = meshes.emplace(e.vsk, std::move(mesh)).first;
        }
        const vita::AliceMesh& mesh = cached->second;
        std::vector<BoneXform> pose;
        if (!e.van.empty() && e.van != "-") {
            auto anim = anims.find(e.van);
            if (anim == anims.end()) {
                vita::AliceAnim a;
                std::string aerr;
                if (vita::load_alice_anim(dir + "/" + e.van, &a, &aerr))
                    anim = anims.emplace(e.van, std::move(a)).first;
                else
                    std::printf("npc: %s: %s\n", e.van.c_str(), aerr.c_str());
            }
            if (anim != anims.end()) {
                const float t = forced_time >= 0.0f ? forced_time
                                                    : e.phase * anim->second.duration;
                vita::alice_pose(mesh, anim->second, t, true, false, &pose);
            }
        }
        if (pose.size() != mesh.bones.size()) {
            pose.resize(mesh.bones.size());
            for (size_t i = 0; i < mesh.bones.size(); ++i) pose[i] = mesh.bones[i].ref;
        }
        const Mat4 world =
            vita::alice_actor_matrix_scaled(Vec3{e.x, e.y, e.z}, e.yaw, e.scale);
        std::vector<Mat4> palette;
        vita::alice_skin_palette(mesh, pose, world, &palette);
        std::vector<vita::AliceDrawVertex> skinned;
        vita::alice_skin_vertices(mesh, palette, &skinned);
        // The skin path writes each vertex's packed world normal (bind normal
        // rotated by the blended palette), so the preview light follows the
        // animation exactly as the device's vertex program does.
        std::vector<float> normals(skinned.size() * 3, 0.0f);
        for (size_t i = 0; i < skinned.size(); ++i) {
            float n[3] = {float(skinned[i].nx) / 127.5f - 1.0f,
                          float(skinned[i].ny) / 127.5f - 1.0f,
                          float(skinned[i].nz) / 127.5f - 1.0f};
            const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (len > 1e-6f)
                for (int k = 0; k < 3; ++k) n[k] /= len;
            for (int k = 0; k < 3; ++k) normals[i * 3 + size_t(k)] = n[k];
        }
        float center[3] = {0, 0, 0}, extent[3] = {0, 0, 0};
        for (size_t i = 0; i < skinned.size(); ++i) {
            const float p[3] = {skinned[i].x, skinned[i].y, skinned[i].z};
            for (int k = 0; k < 3; ++k) {
                center[k] += p[k];
            }
        }
        for (int k = 0; k < 3; ++k) center[k] /= float(skinned.size() ? skinned.size() : 1);
        for (size_t i = 0; i < skinned.size(); ++i) {
            const float p[3] = {skinned[i].x, skinned[i].y, skinned[i].z};
            for (int k = 0; k < 3; ++k) extent[k] = std::max(extent[k], std::fabs(p[k] - center[k]));
        }
        vita::CharacterLight light;
        if (probes && !unlit) light = vita::character_light_from_grid(*probes, center, extent);
        std::vector<float> light_rgb(skinned.size() * 3, 1.0f);
        vita::character_vertex_light(normals.data(), skinned.size(), light, light_rgb.data());
        std::printf("npc: %-22s light ambient %.3f %.3f %.3f dir %.2f %.2f %.2f strength %.2f\n",
                    e.mesh.substr(e.mesh.rfind('.') + 1).c_str(), double(light.ambient[0]),
                    double(light.ambient[1]), double(light.ambient[2]),
                    double(light.direction[0]), double(light.direction[1]),
                    double(light.direction[2]), double(light.strength));
        const uint32_t first_vertex = uint32_t(scene->vertices.size());
        for (size_t i = 0; i < skinned.size(); ++i) {
            const vita::AliceDrawVertex& v = skinned[i];
            RenderVertex rv;
            rv.pos = Vec3{v.x, v.y, v.z};
            rv.normal = Vec3{normals[i * 3], normals[i * 3 + 1], normals[i * 3 + 2]};
            rv.u = half_to_float(v.u);
            rv.v = half_to_float(v.v);
            scene->vertices.push_back(rv);
            scene->vertex_light.push_back(
                Vec3{light_rgb[i * 3], light_rgb[i * 3 + 1], light_rgb[i * 3 + 2]});
            grow_bounds(scene, rv.pos);
        }
        for (const vita::AliceSection& sec : mesh.sections) {
            int mat = -1;
            if (sec.material >= 0 && size_t(sec.material) < mesh.materials.size()) {
                const vita::AliceMaterial& m = mesh.materials[size_t(sec.material)];
                SceneMaterial sm;
                sm.name = m.name;
                sm.two_sided = (m.flags & vita::kAliceTwoSided) != 0;
                sm.masked = (m.flags & vita::kAliceMasked) != 0;
                sm.translucent = (m.flags & vita::kAliceTranslucent) != 0;
                if (m.texture >= 0 && size_t(m.texture) < mesh.textures.size())
                    sm.texture = mesh.textures[size_t(m.texture)];
                mat = int(scene->materials.size());
                scene->materials.push_back(std::move(sm));
                const SceneMaterial& added = scene->materials.back();
                if (!added.texture.empty() && !texture_slot.count(added.texture)) {
                    texture_slot[added.texture] = int(scene->textures.size());
                    scene->textures.push_back(added.texture);
                }
            }
            SceneDraw d;
            d.first_vertex = first_vertex;
            d.vertex_count = uint32_t(skinned.size());
            d.first_index = uint32_t(scene->indices.size());
            d.index_count = sec.index_count;
            d.material = mat;
            for (uint32_t i = 0; i < sec.index_count; ++i)
                scene->indices.push_back(mesh.indices[sec.first_index + i]);
            scene->draws.push_back(d);
            ++draws;
            tris += sec.index_count / 3;
        }
        verts += skinned.size();
        ++actors;
    }
    std::printf("npc: %zu actors, %zu draws, %zu vertices, %zu triangles, %zu textures "
                "from %s\n",
                actors, draws, verts, tris, scene->textures.size(), dir.c_str());
    return draws;
}

// --- software renderer -----------------------------------------------------
struct Image {
    int w = 0;
    int h = 0;
    bool srgb = false;
    int lightmap_encoding = 0; // diagnostic DXT1 range32 / DXT5 RGBM32
    std::vector<uint8_t> rgba;
    std::vector<float> hdr;
};

bool load_image(const std::string& tex_dir, const std::string& name, Image* out, const std::string& encoding = "") {
    TextureData tex;
    std::string err;
    if (!read_vita_texture(tex_dir + "/" + name + ".vtex", &tex, &err))
        return false;
    if (tex.mips.empty()) return false;
    std::vector<uint8_t> rgba;
    if (!decode_texture_mip(tex.mips[0], tex.format, &rgba, &err)) return false;
    if((tex.format==TextureFormat::RGBA16F || tex.format==TextureFormat::RGB9E5) && !decode_texture_mip_float(tex.mips[0],tex.format,&out->hdr,&err))return false;
    if(name.find("_Irradiance_")!=std::string::npos) {
        if(encoding=="dxt1_range32" && tex.format==TextureFormat::DXT1)out->lightmap_encoding=1;
        if(encoding=="dxt5_rgbm32" && tex.format==TextureFormat::DXT5)out->lightmap_encoding=2;
    }
    out->srgb = tex.srgb;
    out->w = tex.mips[0].width;
    out->h = tex.mips[0].height;
    out->rgba = std::move(rgba);
    return true;
}

bool load_image_dirs(const std::string& tex_dir, const std::string& npc_dir,
                     const std::string& name, Image* out, const std::string& encoding = "") {
    if (load_image(tex_dir, name, out, encoding)) return true;
    if (!npc_dir.empty() && load_image(npc_dir + "/textures", name, out)) return true;
    return false;
}

struct Camera {
    Vec3 eye, fwd, right, up;
    float focal = 320.0f;
    int width = 640, height = 360;
    float near = 16.0f; // same near plane as the Vita camera
};

struct ClipV {
    float vx = 0, vy = 0, vz = 0;
    float u = 0, v = 0;
    float u2 = 0, v2 = 0;
    float light[3] = {1, 1, 1};   // per-vertex character light, 1 = level draw
    vita::SceneLightScale light_scale;
};

ClipV lerp(const ClipV& a, const ClipV& b, float t) {
    ClipV r;
    r.vx = a.vx + (b.vx - a.vx) * t;
    r.vy = a.vy + (b.vy - a.vy) * t;
    r.vz = a.vz + (b.vz - a.vz) * t;
    r.u = a.u + (b.u - a.u) * t;
    r.v = a.v + (b.v - a.v) * t;
    r.u2 = a.u2 + (b.u2 - a.u2) * t;
    r.v2 = a.v2 + (b.v2 - a.v2) * t;
    for(int k=0;k<3;++k) r.light[k] = a.light[k] + (b.light[k] - a.light[k]) * t;
    for(int k=0;k<3;++k) {
        r.light_scale.color[k]=a.light_scale.color[k]+(b.light_scale.color[k]-a.light_scale.color[k])*t;
        r.light_scale.direction[k]=a.light_scale.direction[k]+(b.light_scale.direction[k]-a.light_scale.direction[k])*t;
    }
    return r;
}

void sample_image(const std::vector<Image>& images, int texture, float u, float v, float out[4], bool linear) {
    if (texture < 0 || size_t(texture) >= images.size() || images[size_t(texture)].rgba.empty()) {
        out[0] = out[1] = out[2] = out[3] = 1;
        return;
    }
    const Image& img = images[size_t(texture)];
    auto texel = [&](int x, int y, int k) {
        x = (x % img.w + img.w) % img.w; y = (y % img.h + img.h) % img.h;
        return img.hdr.empty()?float(img.rgba[(size_t(y)*img.w+x)*4+k])/255:img.hdr[(size_t(y)*img.w+x)*4+k];
    };
    const float x = (u-std::floor(u))*img.w, y = (v-std::floor(v))*img.h;
    const int ix = int(std::floor(x-.5f)), iy = int(std::floor(y-.5f));
    const float fx = x-.5f-ix, fy = y-.5f-iy;
    for (int k=0;k<4;++k)
        out[k] = linear ? (1-fy)*((1-fx)*texel(ix,iy,k)+fx*texel(ix+1,iy,k)) +
                                  fy*((1-fx)*texel(ix,iy+1,k)+fx*texel(ix+1,iy+1,k))
                        : texel(int(x),int(y),k);
    // Decode AFTER filtering, as the proposed fragment does. RGBM decoding
    // does not commute with bilinear filtering of encoded RGB and alpha.
    if(img.lightmap_encoding)for(int k=0;k<3;++k)
        out[k]*=32.f*(img.lightmap_encoding==2 ? out[3] : 1.f);
}

// Measurement model for the fp16 Horner grade. Each scalar operation is
// rounded to half; fused shader schedules can round differently on hardware.
void grade_lean_preview(float c[3]) {
    auto h = [](float x) { return half_to_float(float_to_half(x)); };
    float q[3] = {h(c[0]), h(c[1]), h(c[2])};
    const float l = h(q[0]*h(.2126f)+q[1]*h(.7152f)+q[2]*h(.0722f));
    const float mid[3] = {.5f,.5f,.3f}, hi[3] = {-1,-1,-.3f};
    const float sh[3] = {.0015f,.0005f,-.00005f};
    for(int k=0;k<3;++k) {
        const float g = h(1 + l*h(h(mid[k])+l*h(hi[k])));
        const float a = h(1-l);
        q[k] = h(q[k]*g+h(h(a*a)*h(sh[k])));
    }
    const float n = h(q[0]*h(.2126f)+q[1]*h(.7152f)+q[2]*h(.0722f));
    for(int k=0;k<3;++k) c[k] = std::clamp(h(n+h(.65f)*(q[k]-n)),0.f,1.f);
}

// Optional host proof counters, measured before early depth rejection.
struct OverdrawProof {
    uint64_t samples[3]{};
    std::vector<uint8_t> masked_union;
    uint64_t final_pixels[3]{};
};
OverdrawProof* overdraw_proof = nullptr;

void render_view(const Scene& scene, const std::vector<Image>& images, const Camera& cam,
                 const std::string& path, bool cut_ceiling = false, bool lighting_before = false,
                 const std::vector<vita::SceneLightScale>* scales = nullptr,
                 bool reference = false, bool grade_before = false,
                 const std::string& grade_mode = "fragment", float display_gamma = 2.2f,
                 vita::PostVolume volume = vita::PostVolume::London, bool hsr_opaque = false) {
    const int w = cam.width, h = cam.height;
    std::vector<uint8_t> color(size_t(w) * size_t(h) * 4);
    std::vector<int> owners(size_t(w) * size_t(h), -1);
    std::vector<int> owner_indices(size_t(w) * size_t(h), -1);
    std::vector<float> depth(size_t(w) * size_t(h), 1e30f);
    std::vector<uint8_t> blend_mask(size_t(w) * size_t(h) * 4, 0);
    // Background: a cool vertical gradient. The engine's post-process grades the
    // cleared colour as well, so it takes the same grade as the scene.
    for (int y = 0; y < h; ++y) {
        const float t = float(y) / float(h);
        float sky[3] = {(20.0f + 18.0f * t) / 255.0f, (22.0f + 20.0f * t) / 255.0f,
                        (28.0f + 26.0f * t) / 255.0f};
        if (!lighting_before && !grade_before && grade_mode != "post" && grade_mode != "post_lut" && grade_mode != "off") {
            if (grade_mode == "fragment_lean") grade_lean_preview(sky);
            else amr::grade::apply_chapter1_l1(sky, sky);
        }
        const uint8_t r = uint8_t(std::clamp(sky[0] * 255.0f, 0.0f, 255.0f));
        const uint8_t g = uint8_t(std::clamp(sky[1] * 255.0f, 0.0f, 255.0f));
        const uint8_t b = uint8_t(std::clamp(sky[2] * 255.0f, 0.0f, 255.0f));
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &color[(size_t(y) * size_t(w) + size_t(x)) * 4];
            p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
        }
    }
    auto project = [&](const ClipV& c, float* sx, float* sy, float* iw) {
        *sx = float(w) * 0.5f + (c.vy / c.vx) * cam.focal;
        *sy = float(h) * 0.5f - (c.vz / c.vx) * cam.focal;
        *iw = 1.0f / c.vx;
    };
    // Match production ordering: opaque/masked depth first, then original
    // blended draws sorted by centroid distance. The old preview interleaved
    // glass with opaque draws, making batching appear to change window pixels.
    std::vector<const SceneDraw*> ordered;
    std::vector<std::pair<float,size_t>> blended;
    for(size_t di=0;di<scene.draws.size();++di) {
        const auto& draw=scene.draws[di];
        const auto* m=draw.material<0?nullptr:&scene.materials[size_t(draw.material)];
        if(!m||!(m->translucent||m->additive||m->modulate)) {ordered.push_back(&draw);continue;}
        double cx=0,cy=0,cz=0;
        for(uint32_t k=0;k<draw.vertex_count;++k) {
            const auto& v=scene.vertices[size_t(draw.first_vertex)+k];cx+=v.pos.x;cy+=v.pos.y;cz+=v.pos.z;
        }
        if(draw.vertex_count){cx/=draw.vertex_count;cy/=draw.vertex_count;cz/=draw.vertex_count;}
        const float dx=float(cx)-cam.eye.x,dy=float(cy)-cam.eye.y,dz=float(cz)-cam.eye.z;
        blended.push_back({dx*dx+dy*dy+dz*dz,di});
    }
    std::sort(blended.begin(),blended.end(),[](const auto& a,const auto& b){return a.first>b.first;});
    if (hsr_opaque) std::stable_partition(ordered.begin(),ordered.end(),[&](const auto* d) {
        return d->material < 0 || !scene.materials[size_t(d->material)].masked;
    });
    for(const auto& item:blended)ordered.push_back(&scene.draws[item.second]);
    if (overdraw_proof) { *overdraw_proof = OverdrawProof{}; overdraw_proof->masked_union.resize(size_t(w)*h); }
    for (const SceneDraw* draw_ptr : ordered) {
        const SceneDraw& draw=*draw_ptr;
        int texture = -1;
        bool masked = false, translucent = false, additive = false, modulate = false;
        if (draw.material >= 0 && size_t(draw.material) < scene.materials.size()) {
            const SceneMaterial& m = scene.materials[size_t(draw.material)];
            masked = m.masked;
            translucent = m.translucent;
            additive = m.additive;
            modulate = m.modulate;
            for (size_t t = 0; t < scene.textures.size(); ++t)
                if (scene.textures[t] == m.texture) texture = int(t);
        }
        int lightmap_texture = -1, direction_texture = -1;
        float dir_scale[3] = {1,1,1};
        float lm_tint[3] = {1, 1, 1};
        if (draw.lightmap >= 0 && size_t(draw.lightmap) < scene.lightmaps.size()) {
            const SceneLightmap& lm = scene.lightmaps[size_t(draw.lightmap)];
            for (size_t t = 0; t < scene.textures.size(); ++t)
                if (scene.textures[t] == lm.texture) lightmap_texture = int(t);
            for (size_t t = 0; t < scene.textures.size(); ++t)
                if (scene.textures[t] == lm.directional_texture) direction_texture = int(t);
            for (int k=0;k<3;++k) dir_scale[k] = lm.directional_scale[k];
            // UV2 is already baked per component; no table transform here.
            for (int k = 0; k < 3; ++k) lm_tint[k] = lm.color_scale[k];
        }
        for (uint32_t i = 0; i + 2 < draw.index_count; i += 3) {
            uint32_t vi[3];
            bool ok = true;
            Vec3 p[3];
            ClipV cv[3];
            for (int k = 0; k < 3; ++k) {
                vi[k] = draw.first_vertex + scene.indices[draw.first_index + i + uint32_t(k)];
                if (vi[k] >= scene.vertices.size()) { ok = false; break; }
                p[k] = scene.vertices[vi[k]].pos;
                const Vec3 rel = sub(p[k], cam.eye);
                cv[k].vx = dot(rel, cam.fwd);
                cv[k].vy = dot(rel, cam.right);
                cv[k].vz = dot(rel, cam.up);
                cv[k].u = half_to_float(float_to_half(scene.vertices[vi[k]].u));
                cv[k].v = half_to_float(float_to_half(scene.vertices[vi[k]].v));
                cv[k].u2 = scene.irradiance ? scene.vertices[vi[k]].u2 : half_to_float(float_to_half(scene.vertices[vi[k]].u2));
                cv[k].v2 = scene.irradiance ? scene.vertices[vi[k]].v2 : half_to_float(float_to_half(scene.vertices[vi[k]].v2));
                if (vi[k] < scene.vertex_light.size()) {
                    const Vec3& l = scene.vertex_light[vi[k]];
                    cv[k].light[0] = l.x; cv[k].light[1] = l.y; cv[k].light[2] = l.z;
                }
                if(scales)cv[k].light_scale=scales->at(vi[k]);
            }
            if (!ok) continue;
            // Clip against the near plane in view space.
            ClipV poly[5];
            int n = 0;
            for (int k = 0; k < 3; ++k) {
                const ClipV& a = cv[k];
                const ClipV& b = cv[(k + 1) % 3];
                const bool ain = a.vx >= cam.near;
                const bool bin = b.vx >= cam.near;
                if (ain) poly[n++] = a;
                if (ain != bin) {
                    const float t = (cam.near - a.vx) / (b.vx - a.vx);
                    poly[n++] = lerp(a, b, t);
                }
            }
            if (n < 3) continue;
            Vec3 face = normalize(cross(sub(p[1], p[0]), sub(p[2], p[0])));
            if (cut_ceiling) {
                const float avgz = (p[0].z + p[1].z + p[2].z) / 3.0f;
                const float midz = (scene.bmin.z + scene.bmax.z) * 0.5f;
                if (std::fabs(face.z) > 0.7f && avgz > midz) continue;
            }
            for (int tri = 1; tri + 1 < n; ++tri) {
                const ClipV* v[3] = {&poly[0], &poly[tri], &poly[tri + 1]};
                float sx[3], sy[3], iw[3];
                for (int k = 0; k < 3; ++k) project(*v[k], &sx[k], &sy[k], &iw[k]);
                const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) -
                                   (sx[2] - sx[0]) * (sy[1] - sy[0]);
                if (std::fabs(area) < 1e-7f) continue;
                const bool two_sided = draw.material >= 0 && scene.materials[size_t(draw.material)].two_sided;
                if (!two_sided && ((preview_cull == "positive" && area > 0) ||
                                   (preview_cull == "negative" && area < 0))) continue;
                int minx = std::max(0, int(std::floor(std::min({sx[0], sx[1], sx[2]}))));
                int maxx = std::min(w - 1, int(std::ceil(std::max({sx[0], sx[1], sx[2]}))));
                int miny = std::max(0, int(std::floor(std::min({sy[0], sy[1], sy[2]}))));
                int maxy = std::min(h - 1, int(std::ceil(std::max({sy[0], sy[1], sy[2]}))));
                for (int y = miny; y <= maxy; ++y) {
                    for (int x = minx; x <= maxx; ++x) {
                        const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                        float w0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                        float w1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                        const float invw = w0 * iw[0] + w1 * iw[1] + w2 * iw[2];
                        if (invw <= 0.0f) continue;
                        const float z = 1.0f / invw;
                        if (overdraw_proof) {
                            const int cls = (translucent || additive || modulate) ? 2 : masked ? 1 : 0;
                            ++overdraw_proof->samples[cls];
                            if (masked) overdraw_proof->masked_union[size_t(y)*w+x] = 1;
                        }
                        if (z >= depth[size_t(y) * size_t(w) + size_t(x)]) continue;
                        const float u = (w0 * v[0]->u * iw[0] + w1 * v[1]->u * iw[1] +
                                         w2 * v[2]->u * iw[2]) / invw;
                        const float vv = (w0 * v[0]->v * iw[0] + w1 * v[1]->v * iw[1] +
                                          w2 * v[2]->v * iw[2]) / invw;
                        float tex[4];
                        sample_image(images, texture, u, vv, tex, true);
                        if (masked && tex[3] < .5f) continue;
                        if (texture < 0) tex[0] = tex[1] = tex[2] = .1f;
                        if (!lighting_before && texture >= 0 && images[size_t(texture)].srgb)
                            for (int k=0;k<3;++k) tex[k] = reference ? vita::xbox_gamma_to_linear(tex[k]) : vita::xbox_gamma_to_linear_fast(tex[k]);
                        float lm_rgb[3] = {1.0f, 1.0f, 1.0f};
                        if (lightmap_texture >= 0) {
                            const float lu = (w0 * v[0]->u2 * iw[0] + w1 * v[1]->u2 * iw[1] +
                                              w2 * v[2]->u2 * iw[2]) / invw;
                            const float lv = (w0 * v[0]->v2 * iw[0] + w1 * v[1]->v2 * iw[1] +
                                              w2 * v[2]->v2 * iw[2]) / invw;
                            float lmt[4], direction[4];
                            sample_image(images, lightmap_texture, lu, lv, lmt, !lighting_before);
                            sample_image(images, direction_texture, lu, lv, direction, true);
                            float intensity = direction_texture >= 0 ?
                                vita::flat_directional_light(direction, dir_scale) : 1;
                            float color_scale[3]={lm_tint[0],lm_tint[1],lm_tint[2]};
                            if(scales) {
                                intensity=0;
                                for(int k=0;k<3;++k) {
                                    const float ds=(w0*v[0]->light_scale.direction[k]*iw[0] + w1*v[1]->light_scale.direction[k]*iw[1] + w2*v[2]->light_scale.direction[k]*iw[2])/invw;
                                    color_scale[k]=(w0*v[0]->light_scale.color[k]*iw[0] + w1*v[1]->light_scale.color[k]*iw[1] + w2*v[2]->light_scale.color[k]*iw[2])/invw;
                                    intensity+=direction[k]*ds;
                                }
                            }
                            for (int k=0;k<3;++k)
                                lm_rgb[k] = lighting_before ? std::max(.12f, lmt[k]*lm_tint[k]*2) :
                                                             lmt[k]*color_scale[k]*intensity;
                        }
                        // Character light travels per vertex (the Vita's
                        // tex_char_v computes the same value in its vertex
                        // program); the level's draws leave it at 1.
                        float char_light[3] = {1, 1, 1};
                        for (int k = 0; k < 3; ++k)
                            char_light[k] = (w0 * v[0]->light[k] * iw[0] +
                                             w1 * v[1]->light[k] * iw[1] +
                                             w2 * v[2]->light[k] * iw[2]) / invw;
                        // Match the static scene fragment tint before encoding.
                        const float gain = additive ? 0.12f : 1.0f;
                        float shaded[3];
                        for (int k = 0; k < 3; ++k) {
                            float f = tex[k] * gain * lm_rgb[k] * char_light[k];
                            if (!lighting_before)
                                f = reference ? vita::xbox_linear_to_gamma(f)
                                              : vita::xbox_linear_to_gamma_fast(f);
                            shaded[k] = std::clamp(f, 0.0f, 1.0f);
                        }
                        // The lit and character fragment programs apply this
                        // grade to their encoded output (shaders/*.cg).
                        if (!lighting_before && !grade_before && grade_mode != "post" && grade_mode != "post_lut" && grade_mode != "off") {
                            if (grade_mode == "fragment_lean") grade_lean_preview(shaded);
                            else amr::grade::apply_chapter1_l1(shaded, shaded);
                        }
                        owners[size_t(y)*size_t(w)+size_t(x)] = int(draw_ptr-scene.draws.data());
                        owner_indices[size_t(y)*size_t(w)+size_t(x)] = int(draw.first_index+i);
                        uint8_t* px4 = &color[(size_t(y) * size_t(w) + size_t(x)) * 4];
                        const uint8_t r = uint8_t(std::clamp(shaded[0]*255.0f, 0.0f, 255.0f));
                        const uint8_t g = uint8_t(std::clamp(shaded[1]*255.0f, 0.0f, 255.0f));
                        const uint8_t b = uint8_t(std::clamp(shaded[2]*255.0f, 0.0f, 255.0f));
                        if (additive) {
                            px4[0] = uint8_t(std::min(255, px4[0] + r));
                            px4[1] = uint8_t(std::min(255, px4[1] + g));
                            px4[2] = uint8_t(std::min(255, px4[2] + b));
                        } else if (modulate) {
                            px4[0] = uint8_t(float(px4[0]) * float(r) / 255.0f);
                            px4[1] = uint8_t(float(px4[1]) * float(g) / 255.0f);
                            px4[2] = uint8_t(float(px4[2]) * float(b) / 255.0f);
                        } else if (translucent) {
                            const float alpha = std::clamp(tex[3], 0.f, 1.f);
                            const uint8_t src[] = {r, g, b};
                            for (int k = 0; k < 3; ++k)
                                px4[k] = uint8_t(src[k]*alpha + px4[k]*(1.f-alpha));
                        } else {
                            px4[0] = r; px4[1] = g; px4[2] = b;
                        }
                        px4[3] = 255;
                        if (additive || modulate || translucent) {
                            const size_t m=(size_t(y)*size_t(w)+size_t(x))*4;
                            for(int k=0;k<4;++k) blend_mask[m+k]=255;
                        }
                        if (!additive && !modulate && !translucent)
                            depth[size_t(y) * size_t(w) + size_t(x)] = z;
                    }
                }
            }
        }
    }
    if ((grade_mode == "post" || grade_mode == "post_lut") && !lighting_before && !grade_before) {
        vita::PostLut lut; lut.rebuild(display_gamma, volume);
        for (size_t i=0;i<color.size();i+=4) {
            float c[3] = {color[i]/255.f,color[i+1]/255.f,color[i+2]/255.f};
            if (grade_mode == "post_lut") lut.apply(c,c);
            else vita::pc_post(c, c, display_gamma, volume);
            for(int k=0;k<3;++k) color[i+k] = uint8_t(std::clamp(c[k]*255.f,0.f,255.f));
        }
    }
    if (overdraw_proof) for (int owner : owners) if (owner >= 0) {
        const auto& d = scene.draws[size_t(owner)];
        const auto* m = d.material < 0 ? nullptr : &scene.materials[size_t(d.material)];
        ++overdraw_proof->final_pixels[m && (m->translucent || m->additive || m->modulate) ? 2 : m && m->masked ? 1 : 0];
    }
    write_png(path, color.data(), w, h);
    if (grade_mode == "fragment") write_png(path + ".blend.png", blend_mask.data(), w, h);
    if (preview_owners) for (int kind = 0; kind < 2; ++kind) {
        const std::string sidecar = path + (kind ? ".indices.ppm" : ".owners.ppm");
        std::FILE* ids = std::fopen(sidecar.c_str(), "wb");
        if (ids) {
            std::fprintf(ids, "P6\n%d %d\n255\n", w, h);
            for (int id : kind ? owner_indices : owners) {
                const unsigned n = unsigned(id+1);
                const uint8_t rgb[3] = {uint8_t(n>>16), uint8_t(n>>8), uint8_t(n)};
                std::fwrite(rgb, 1, 3, ids);
            }
            std::fclose(ids);
        }
    }


}

// --- cooked native data -------------------------------------------------------
// The whole serialized export and the offset of its cooked native data: the
// byte after the None that ends the tagged property list. Same walk as the core
// decoders (state frame, NetIndex, then 0/4/8/12/16 bytes of template record
// for subobjects; the longest list that ends on None wins).
struct NativeExport {
    std::vector<uint8_t> bytes;
    size_t tail = 0;
};

bool native_tag_type(const Name& type) {
    static const Name kTypes[] = {
        names().make("ByteProperty"),     names().make("IntProperty"),
        names().make("BoolProperty"),     names().make("FloatProperty"),
        names().make("ObjectProperty"),   names().make("ClassProperty"),
        names().make("ComponentProperty"), names().make("NameProperty"),
        names().make("StrProperty"),      names().make("StructProperty"),
        names().make("ArrayProperty"),    names().make("MapProperty"),
        names().make("DelegateProperty"), names().make("InterfaceProperty")};
    for (const Name& t : kTypes)
        if (t == type) return true;
    return false;
}

bool read_native_export(const Object* o, NativeExport* out) {
    if (!o || !o->package || o->export_index < 0) return false;
    const Package& pkg = *o->package;
    const size_t index = size_t(o->export_index);
    if (index >= pkg.exports().size()) return false;
    const ExportEntry& ex = pkg.exports()[index];
    if (ex.serial_size <= 0) return false;
    out->bytes.resize(size_t(ex.serial_size));
    if (!pkg.read_range(uint64_t(uint32_t(ex.serial_offset)), out->bytes.data(), out->bytes.size()))
        return false;
    const uint8_t* d = out->bytes.data();
    const size_t n = out->bytes.size();
    Reader head(d, n, true);
    size_t base = 0;
    if (ex.object_flags & RF_HasStack) {
        // Node, StateNode, ProbeMask, LatentAction, stack count, stack, Offset.
        const int32_t node = head.i32();
        head.seek(18);
        const int32_t count = head.i32();
        if (!head.ok() || count < 0 || count > 4096) return false;
        base = 22 + size_t(count) * 12 + (node != 0 ? 4 : 0);
    }
    base += 4;  // NetIndex
    static const Name kStruct = names().make("StructProperty");
    static const Name kBool = names().make("BoolProperty");
    static const Name kByte = names().make("ByteProperty");
    const size_t offsets[] = {0, 4, 8, 12, 16};
    size_t best_end = 0, best_score = 0;
    for (size_t k = 0; k < (ex.outer > 0 ? 5u : 1u); ++k) {
        Reader r(d, n, true);
        r.seek(base + offsets[k]);
        size_t tags = 0;
        bool ended = false;
        for (int guard = 0; guard < 65536 && r.ok(); ++guard) {
            const Name name = pkg.read_name(r);
            if (!r.ok()) break;
            if (name.none()) {
                ended = true;
                break;
            }
            const Name type = pkg.read_name(r);
            if (!r.ok() || !native_tag_type(type)) break;
            const int32_t size = r.i32();
            r.i32();  // array index
            if (type == kStruct || type == kByte) pkg.read_name(r);
            else if (type == kBool) r.u8();
            if (!r.ok() || size < 0) break;
            r.skip(size_t(size));
            ++tags;
        }
        if (ended && r.ok() && tags + 1 > best_score) {
            best_score = tags + 1;
            best_end = r.pos();
        }
    }
    if (!best_score) return false;
    out->tail = best_end;
    return true;
}

// --- material resource recovery -------------------------------------------------
// The Xenon cook strips a Material's editor Expressions, so the expression rule
// of core/material.cpp finds no texture for some graphs. The cooked
// FMaterialResource after the tagged list still names every texture the
// compiled shader samples: compile errors (FStrings), the texture dependency
// map (object, int), the longest dependency chain, the material GUID,
// NumUserTexCoords, then UniformExpressionTextures. The header is validated
// field by field and every populated slot must resolve to a Texture, so a tagged
// list that hides its true end is found by scanning forward from it.
bool material_resource_textures(Linker& lk, Object* material, std::vector<Object*>* out) {
    out->clear();
    NativeExport body;
    if (!read_native_export(material, &body)) return false;
    std::vector<Object*> found;
    auto decode_at = [&](size_t at) -> bool {
        Reader r(body.bytes.data(), body.bytes.size(), true);
        r.seek(at);
        const uint32_t errors = r.u32();
        if (!r.ok() || errors > 64) return false;
        for (uint32_t i = 0; i < errors; ++i) {
            const int32_t len = r.i32();
            if (!r.ok() || len < -4096 || len > 4096) return false;
            r.skip(size_t(len < 0 ? -int64_t(len) * 2 : int64_t(len)));
        }
        const uint32_t dependencies = r.u32();
        if (!r.ok() || dependencies > 4096) return false;
        r.skip(size_t(dependencies) * 8);
        const int32_t longest = r.i32();
        if (!r.ok() || longest < 0 || longest > 64) return false;
        r.skip(16);  // material GUID
        const uint32_t coordinates = r.u32();
        const uint32_t count = r.u32();
        if (!r.ok() || coordinates > 8 || count == 0 || count > 128) return false;
        found.clear();
        for (uint32_t i = 0; i < count; ++i) {
            const int32_t ref = r.i32();
            // Both editions store the river's five texture references and
            // a final empty slot on the waterfall. Accept that exact layout
            // only at the parsed resource boundary, never on a scan hit.
            if (r.ok() && !ref && at == body.tail && count == 6 && i == 5 &&
                material->name == names().make("BloodWaterfall_Mat")) continue;
            if (!r.ok() || ref == 0 || ref == std::numeric_limits<int32_t>::min()) return false;
            Object* texture = lk.resolve(material->package, ref);
            if (!texture || !class_named(texture, "Texture")) return false;
            found.push_back(texture);
        }
        return true;
    };
    for (size_t at = body.tail; at + 40 <= body.bytes.size(); ++at)
        if (decode_at(at)) {
            *out = found;
            return true;
        }
    return false;
}

std::vector<std::string> name_tokens(const std::string& name) {
    std::vector<std::string> tokens(1);
    for (char c : lower(name)) {
        if (c == '_') tokens.emplace_back();
        else tokens.back().push_back(c);
    }
    return tokens;
}

// Normal, specular, cube, distortion and gradient maps are never the colour.
bool non_diffuse_texture(const Object* texture) {
    if (!texture || class_named(texture, "TextureCube") || !class_named(texture, "Texture2D") ||
        class_named(texture, "LightMapTexture2D"))
        return true;
    const std::string low = lower(names().str(texture->name));
    for (const char* part : {"cubemap", "normal", "spec", "distortion", "gradient"})
        if (low.find(part) != std::string::npos) return true;
    for (const std::string& token : name_tokens(low))
        if (token == "nm" || token == "sm") return true;
    return false;
}

bool diffuse_suffix(const Object* texture) {
    for (const std::string& token : name_tokens(names().str(texture->name)))
        if (token == "dm" || token == "dma") return true;
    return false;
}

std::string alnum_lower(const std::string& s) {
    std::string r;
    for (char c : lower(s))
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) r.push_back(c);
    return r;
}

size_t longest_common_run(const std::string& a, const std::string& b) {
    size_t best = 0;
    for (size_t i = 0; i < a.size(); ++i)
        for (size_t j = 0; j < b.size(); ++j) {
            size_t k = 0;
            while (i + k < a.size() && j + k < b.size() && a[i + k] == b[j + k]) ++k;
            best = std::max(best, k);
        }
    return best;
}

// Texture parameter overrides of one material instance, in authored order.
void instance_texture_parameters(Object* instance, std::vector<Object*>* out) {
    Property* p = find_prop(instance, "TextureParameterValues");
    Property* inner = p ? prop_inner(p) : nullptr;
    Struct* type = inner ? prop_struct_type(inner) : nullptr;
    const int32_t stride = inner ? prop_element_stride(inner) : 0;
    if (!p || p->pk != PropKind::Array || !type || stride <= 0 || !instance->props) return;
    Property* value = nullptr;
    for (Property* q : type->all_props)
        if (q->name == names().make("ParameterValue")) value = q;
    const auto* a = reinterpret_cast<const ScriptArray*>(instance->props + p->offset);
    if (!value || (value->pk != PropKind::Object && value->pk != PropKind::Component) ||
        value->offset < 0 || size_t(value->offset) + sizeof(Object*) > size_t(stride) ||
        !a->data || a->num <= 0)
        return;
    for (int32_t i = 0; i < a->num; ++i) {
        Object* texture = nullptr;
        std::memcpy(&texture, static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride) +
                                  size_t(value->offset), sizeof texture);
        if (texture) out->push_back(texture);
    }
}

// Fills the diffuse of a material the expression rule left unresolved. The
// authored blend and two-sided flags already in `info` are kept. Candidates are
// the instance overrides (nearest first), then each level's cooked resource.
// A _DM/_DMA name wins; otherwise the texture sharing the longest name run
// with the material stem (WaterFall, MacroWaterfall, DustMotes, Stars).
bool recover_material_texture(Linker& lk, Object* material, MaterialInfo* info) {
    std::vector<Object*> candidates, resource;
    std::set<Object*> visited;
    for (Object* level = material; level && visited.insert(level).second && visited.size() <= 64;
         level = prop_object(level, "Parent")) {
        if (class_named(level, "MaterialInstanceConstant") || class_named(level, "MaterialInstance"))
            instance_texture_parameters(level, &candidates);
        if (material_resource_textures(lk, level, &resource))
            candidates.insert(candidates.end(), resource.begin(), resource.end());
        if (candidates.size() > 1024) break;
    }
    const Object* best = nullptr;
    for (const Object* t : candidates)
        if (!non_diffuse_texture(t) && diffuse_suffix(t)) { best = t; break; }
    if (!best) {
        std::string stem = names().str(material->name);
        for (const char* cut : {"_mat", "_inst"}) {
            const size_t at = lower(stem).find(cut);
            if (at != std::string::npos) stem = stem.substr(0, at);
        }
        const std::string want = alnum_lower(stem);
        size_t best_run = 0;
        for (const Object* t : candidates) {
            if (non_diffuse_texture(t)) continue;
            const size_t run = longest_common_run(want, alnum_lower(names().str(t->name)));
            if (!best || run > best_run) {
                best = t;
                best_run = run;
            }
        }
    }
    if (!best) return false;
    info->texture = const_cast<Object*>(best);
    info->texture_name = names().str(best->name);
    info->rule = "material resource " + info->texture_name;
    info->unresolved = false;
    return true;
}

// --- terrain -------------------------------------------------------------------
// Engine.Terrain draws from the same cooked samples the ALC3 terrain section
// collides with (core/collision.cpp cook_terrain): each TerrainComponent's
// cooked collision vertices are world positions on the TrueSectionSize grid,
// the authored hole is read at the MaxTesselationLevel patch origin and the
// diagonal per cell (alc3::terrain_cell_flags). One opaque draw per actor
// samples an offline composite of the weighted layer diffuses.
struct TerrainLightmap {
    Object* color = nullptr;
    Object* directional = nullptr;
    float color_scale[3] = {1, 1, 1};
    float directional_scale[3] = {1, 1, 1};
    float uv_scale[2] = {1, 1};
    float uv_bias[2] = {0, 0};
};

struct TerrainSection {
    Object* component = nullptr;
    int32_t base_x = 0, base_y = 0, cells_x = 0, cells_y = 0;
    std::vector<Vec3> vertices;  // (cells_x + 1) * (cells_y + 1), world space
    bool lit = false;
    TerrainLightmap lightmap;
    uint32_t visible_cells = 0;
};

struct TerrainLayer {
    Object* terrain_material = nullptr;
    MaterialInfo info;
    float mapping_scale = 1, mapping_rotation = 0, pan_u = 0, pan_v = 0;
    std::vector<uint8_t> weight;  // NumVerticesX * NumVerticesY, sums to 255
};

struct TerrainActor {
    Object* actor = nullptr;
    std::string level, name;
    int32_t width = 0, height = 0, max_tess = 1;
    std::vector<uint16_t> heights;
    std::vector<uint8_t> info;
    std::vector<std::vector<uint8_t>> alpha;
    std::vector<Object*> weight_maps;
    float matrix[16];
    float scale[3] = {1, 1, 1};
    std::vector<TerrainSection> sections;
    std::vector<TerrainLayer> layers;
};

int32_t prop_int(Object* o, const char* name, int32_t def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Int || !o->props) return def;
    int32_t v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

// One element of an array of structs: the field `field` as raw bytes.
const uint8_t* struct_field(Property* array, const void* element, const char* field,
                            PropKind* kind) {
    Property* inner = array ? prop_inner(array) : nullptr;
    Struct* type = inner ? prop_struct_type(inner) : nullptr;
    if (!type) return nullptr;
    for (Property* f : type->all_props)
        if (f->name == names().make(field)) {
            if (kind) *kind = f->pk;
            return static_cast<const uint8_t*>(element) + f->offset;
        }
    return nullptr;
}

template <class Visit>
void visit_struct_array(Object* o, const char* name, Visit visit) {
    Property* p = find_prop(o, name);
    Property* inner = p ? prop_inner(p) : nullptr;
    const int32_t stride = inner ? prop_element_stride(inner) : 0;
    if (!p || p->pk != PropKind::Array || stride <= 0 || !o->props) return;
    const auto* a = reinterpret_cast<const ScriptArray*>(o->props + p->offset);
    for (int32_t i = 0; a->data && i < a->num; ++i)
        visit(p, static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride));
}

Object* field_object(Property* array, const uint8_t* element, const char* field) {
    PropKind kind{};
    const uint8_t* v = struct_field(array, element, field, &kind);
    Object* o = nullptr;
    if (v && kind == PropKind::Object) std::memcpy(&o, v, sizeof o);
    return o;
}

// Lightbeam_Parent_Mat uses DustPanner as a scrolling multiplier. Sampling
// that alone lights the entire trapezoid. The one available scene sample
// should carry the beam silhouette, authored on the instance in mesh UV0.
Object* lightbeam_falloff(const MaterialInfo& info) {
    if (info.name != "SunLightBeam_Wisp_Mat_INST" &&
        info.name != "SunLightBeam_Wisp_Mat_INST_test") return nullptr;
    Object* mask = nullptr;
    visit_struct_array(info.material, "TextureParameterValues", [&](Property* a, const uint8_t* e) {
        PropKind kind{};
        const uint8_t* p = struct_field(a, e, "ParameterName", &kind);
        if (!p || kind != PropKind::Name) return;
        Name n;
        std::memcpy(&n, p, sizeof n);
        if (n == names().make("FalloffTexture03")) mask = field_object(a, e, "ParameterValue");
    });
    return is_level_texture(mask) ? mask : nullptr;
}

float field_float(Property* array, const uint8_t* element, const char* field, float def) {
    PropKind kind{};
    const uint8_t* v = struct_field(array, element, field, &kind);
    float f = def;
    if (v && kind == PropKind::Float) std::memcpy(&f, v, 4);
    return f;
}

int32_t field_int(Property* array, const uint8_t* element, const char* field, int32_t def) {
    PropKind kind{};
    const uint8_t* v = struct_field(array, element, field, &kind);
    int32_t i = def;
    if (v && kind == PropKind::Int) std::memcpy(&i, v, 4);
    return i;
}

bool decode_terrain_actor(Linker& lk, Object* actor, TerrainActor* out, std::string* why) {
    out->actor = actor;
    out->level = actor->package->name();
    out->name = names().str(actor->name);
    out->width = prop_int(actor, "NumVerticesX", 0);
    out->height = prop_int(actor, "NumVerticesY", 0);
    out->max_tess = prop_int(actor, "MaxTesselationLevel", 4);
    const int32_t w = out->width, h = out->height;
    if (w < 2 || h < 2 || w > 4096 || h > 4096 || out->max_tess <= 0 || out->max_tess > 16 ||
        (out->max_tess & (out->max_tess - 1))) {
        *why = "heightmap dimensions or tessellation";
        return false;
    }
    collision_actor_transform(actor, out->matrix, out->scale);
    NativeExport body;
    if (!read_native_export(actor, &body)) {
        *why = "terrain native tail";
        return false;
    }
    // ATerrain native tail: Heights (WORD grid), InfoData (BYTE grid),
    // AlphaMaps (BYTE grids), WeightedTextureMaps (texture references).
    Reader r(body.bytes.data(), body.bytes.size(), true);
    r.seek(body.tail);
    const uint32_t samples = uint32_t(w) * uint32_t(h);
    if (r.u32() != samples || !r.ok()) {
        *why = "height grid length";
        return false;
    }
    out->heights.resize(samples);
    for (uint16_t& v : out->heights) v = r.u16();
    if (r.u32() != samples || !r.ok() || r.remaining() < samples) {
        *why = "visibility grid length";
        return false;
    }
    out->info.assign(r.here(), r.here() + samples);
    r.skip(samples);
    const uint32_t maps = r.u32();
    if (!r.ok() || maps > 64) {
        *why = "alpha map count";
        return false;
    }
    for (uint32_t i = 0; i < maps; ++i) {
        if (r.u32() != samples || !r.ok() || r.remaining() < samples) {
            *why = "alpha map length";
            return false;
        }
        out->alpha.emplace_back(r.here(), r.here() + samples);
        r.skip(samples);
    }
    const uint32_t weight_maps = r.u32();
    if (!r.ok() || weight_maps > 16) {
        *why = "weight map count";
        return false;
    }
    for (uint32_t i = 0; i < weight_maps; ++i) {
        const int32_t ref = r.i32();
        out->weight_maps.push_back(ref ? lk.resolve(actor->package, ref) : nullptr);
    }
    if (!r.ok()) {
        *why = "weight map references";
        return false;
    }
    return true;
}

// TerrainComponent native tail: CollisionVertices (FVector), the BV tree
// (37-byte FTerrainBVNode: FBox, bIsLeaf, four WORDs), PatchBounds (three
// floats each), then the FLightMap2D (type 2, GUIDs, three texture/scale
// slots, CoordinateScale, CoordinateBias) laid out as a mesh component's.
bool decode_terrain_section(Linker& lk, Object* component, TerrainSection* out, std::string* why) {
    out->component = component;
    out->base_x = prop_int(component, "SectionBaseX", -1);
    out->base_y = prop_int(component, "SectionBaseY", -1);
    out->cells_x = prop_int(component, "TrueSectionSizeX", 0);
    out->cells_y = prop_int(component, "TrueSectionSizeY", 0);
    if (out->base_x < 0 || out->base_y < 0 || out->cells_x <= 0 || out->cells_y <= 0 ||
        out->cells_x > 256 || out->cells_y > 256 ||
        uint64_t(out->cells_x + 1) * uint64_t(out->cells_y + 1) > 65535) {
        *why = "section dimensions";
        return false;
    }
    NativeExport body;
    if (!read_native_export(component, &body)) {
        *why = "component native tail";
        return false;
    }
    Reader r(body.bytes.data(), body.bytes.size(), true);
    r.seek(body.tail);
    const uint32_t count = r.u32();
    if (!r.ok() || count != uint32_t(out->cells_x + 1) * uint32_t(out->cells_y + 1) ||
        r.remaining() < size_t(count) * 12) {
        *why = "cooked collision vertex count";
        return false;
    }
    out->vertices.resize(count);
    for (Vec3& p : out->vertices) {
        p.x = r.f32();
        p.y = r.f32();
        p.z = r.f32();
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            *why = "nonfinite cooked vertex";
            return false;
        }
    }
    const uint32_t nodes = r.u32();
    if (!r.ok() || nodes > 65536) {
        *why = "BV tree";
        return false;
    }
    if (r.remaining() < size_t(nodes) * 37) {
        *why = "BV tree truncated";
        return false;
    }
    r.skip(size_t(nodes) * 37);
    const uint32_t bounds = r.u32();
    if (!r.ok() || bounds > 65536 || r.remaining() < size_t(bounds) * 12) {
        *why = "patch bounds";
        return false;
    }
    r.skip(size_t(bounds) * 12);
    const int32_t type = r.i32();
    if (!r.ok()) {
        *why = "light map type truncated";
        return false;
    }
    if (type == 0) return true;  // serialized null lightmap (unlit component)
    const int32_t guids = r.i32();
    if (!r.ok() || type != 2 || guids < 0 || guids > 4096 || r.remaining() < size_t(guids) * 16) {
        *why = "light map type";
        return false;
    }
    r.skip(size_t(guids) * 16);
    TerrainLightmap lm;
    for (int slot = 0; slot < 3; ++slot) {
        const int32_t ref = r.i32();
        float s[3];
        for (float& v : s) v = r.f32();
        if (!r.ok() || ref == std::numeric_limits<int32_t>::min()) {
            *why = "light map slot";
            return false;
        }
        for (float v : s)
            if (!std::isfinite(v)) {
                *why = "nonfinite light map scale";
                return false;
            }
        Object* texture = ref ? lk.resolve(component->package, ref) : nullptr;
        if (!texture) continue;
        const std::string name = names().str(texture->name);
        if (name.find("Directional") != std::string::npos && !lm.directional) {
            lm.directional = texture;
            std::memcpy(lm.directional_scale, s, sizeof s);
        } else if (!lm.color) {
            lm.color = texture;
            std::memcpy(lm.color_scale, s, sizeof s);
        }
    }
    for (float& v : lm.uv_scale) v = r.f32();
    for (float& v : lm.uv_bias) v = r.f32();
    const bool uv_ok = std::isfinite(lm.uv_scale[0]) && std::isfinite(lm.uv_scale[1]) &&
                       std::isfinite(lm.uv_bias[0]) && std::isfinite(lm.uv_bias[1]) &&
                       lm.uv_scale[0] > 0.f && lm.uv_scale[1] > 0.f &&
                       lm.uv_scale[0] <= 1.001f && lm.uv_scale[1] <= 1.001f &&
                       lm.uv_bias[0] >= -1.f && lm.uv_bias[0] <= 2.f &&
                       lm.uv_bias[1] >= -1.f && lm.uv_bias[1] <= 2.f;
    if (!r.ok() || r.remaining() != 0 || !lm.color || !uv_ok) {
        *why = "light map layout";
        return false;
    }
    out->lightmap = lm;
    out->lit = true;
    return true;
}

// CookedPS3 returns decoded weights. Read Xenos weight maps raw so placement is
// explicit: a surface no wider than 16 texels sits in the right half of its
// 32-texel tile (the core untiler only places exactly 16). The placement is
// proven by the cooked weights summing to 255 at every sample; the other
// three candidates are only tried, and reported, if that proof fails.
bool decode_weight_maps(const std::vector<Object*>& textures, int32_t width, int32_t height, bool ps3,
                        std::vector<std::vector<std::array<uint8_t, 4>>>* out,
                        int* offset_x, int* offset_y, std::string* why) {
    if (textures.empty() || width <= 0 || height <= 0) {
        *why = "no weight maps";
        return false;
    }
    const int tiled_w = (width + 31) & ~31, tiled_h = (height + 31) & ~31;
    const size_t min_bytes = size_t(tiled_w) * size_t(tiled_h) * 4;
    std::vector<std::vector<uint8_t>> raws(textures.size());
    TextureCacheSet no_cache("", ps3 ? TexturePlatform::PS3TerrainWeights : TexturePlatform::Xenon);
    for (size_t m = 0; m < textures.size(); ++m) {
        Object* texture = textures[m];
        TextureData tex;
        if (!texture || !load_texture(texture, no_cache, 0, &tex, why) || tex.mips.empty()) return false;
        const TextureMip& mip = tex.mips[0];
        if (tex.format != TextureFormat::A8R8G8B8 || mip.width != width || mip.height != height ||
            mip.in_tfc || mip.compressed || mip.bulk_size <= 0) {
            *why = "weight map is not an inline A8R8G8B8 actor grid";
            return false;
        }
        if (ps3) {
            if (mip.data.size() != size_t(width) * size_t(height) * 4) {
                *why = "invalid linear PS3 weight grid";
                return false;
            }
            raws[m] = std::move(tex.mips[0].data);
            continue;
        }
        raws[m].resize(size_t(mip.bulk_size));
        if (!texture->package->read_range(mip.data_offset, raws[m].data(), raws[m].size())) {
            *why = "weight map bulk read";
            return false;
        }
        swap_texture_words(raws[m].data(), raws[m].size(), TextureFormat::A8R8G8B8);
        if (raws[m].size() < min_bytes) {
            *why = "weight map bulk is short";
            return false;
        }
    }
    const int packed_x = width <= 16 ? 16 : 0;
    const int candidates[4][2] = {{packed_x, 0}, {16 - packed_x, 0}, {packed_x, 16}, {16 - packed_x, 16}};
    const size_t samples = size_t(width) * size_t(height);
    for (const auto& c : candidates) {
        if (ps3 && (c[0] || c[1])) continue;
        out->assign(textures.size(), std::vector<std::array<uint8_t, 4>>(samples));
        bool ok = true;
        for (int y = 0; y < height && ok; ++y)
            for (int x = 0; x < width && ok; ++x) {
                const size_t idx = size_t(y) * size_t(width) + size_t(x);
                const size_t at = ps3 ? idx : xbox360_tiled_offset(x + c[0], y + c[1], tiled_w, 2);
                if (at >= (ps3 ? samples : size_t(tiled_w) * size_t(tiled_h))) {
                    ok = false;
                    break;
                }
                int sum = 0;
                for (size_t m = 0; m < textures.size(); ++m) {
                    auto& texel = (*out)[m][idx];
                    std::memcpy(texel.data(), raws[m].data() + size_t(at) * 4, 4);  // B, G, R, A
                    sum += texel[0] + texel[1] + texel[2] + texel[3];
                }
                ok = sum == 255;
            }
        if (ok) {
            *offset_x = c[0];
            *offset_y = c[1];
            return true;
        }
    }
    *why = "no tile placement gives weights that sum to 255";
    return false;
}

// UE3 weights from the native alpha maps, top layer first: each layer takes
// alpha * remaining / 255 and the bottom layer the rest. A layer without an
// alpha map above the base contributes nothing.
std::vector<std::vector<int>> alpha_layer_weights(const TerrainActor& t,
                                                  const std::vector<int32_t>& alpha_index) {
    const size_t samples = size_t(t.width) * size_t(t.height);
    std::vector<std::vector<int>> weights(alpha_index.size(), std::vector<int>(samples, 0));
    for (size_t s = 0; s < samples; ++s) {
        int remaining = 255;
        for (int layer = int(alpha_index.size()) - 1; layer >= 0; --layer) {
            const int32_t index = alpha_index[size_t(layer)];
            const int alpha = layer == 0 ? 255 :
                              index >= 0 && size_t(index) < t.alpha.size() ? t.alpha[size_t(index)][s] : 0;
            const int w = layer == 0 ? remaining : alpha * remaining / 255;
            weights[size_t(layer)][s] = w;
            remaining -= w;
        }
    }
    return weights;
}

// Linear-light pyramid of a decoded scene texture (all stored mips).
struct LinearPyramid {
    std::vector<int> w, h;
    std::vector<std::vector<float>> rgb;
};

bool load_linear_pyramid(const std::string& path, LinearPyramid* out, std::string* why) {
    TextureData tex;
    if (!read_vita_texture(path, &tex, why) || tex.mips.empty()) return false;
    for (const TextureMip& mip : tex.mips) {
        std::vector<uint8_t> rgba;
        if (!decode_texture_mip(mip, tex.format, &rgba, why)) return false;
        std::vector<float> rgb(size_t(mip.width) * size_t(mip.height) * 3);
        for (size_t i = 0; i < size_t(mip.width) * size_t(mip.height); ++i)
            for (int k = 0; k < 3; ++k) {
                const float c = float(rgba[i * 4 + size_t(k)]) / 255.0f;
                rgb[i * 3 + size_t(k)] = tex.srgb ? vita::xbox_gamma_to_linear(c) : c;
            }
        out->w.push_back(mip.width);
        out->h.push_back(mip.height);
        out->rgb.push_back(std::move(rgb));
    }
    return true;
}

void sample_wrapped(const LinearPyramid& p, size_t level, float u, float v, float out[3]) {
    const int w = p.w[level], h = p.h[level];
    const float x = (u - std::floor(u)) * float(w) - 0.5f, y = (v - std::floor(v)) * float(h) - 0.5f;
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    const float fx = x - float(ix), fy = y - float(iy);
    auto at = [&](int xx, int yy, int k) {
        xx = (xx % w + w) % w;
        yy = (yy % h + h) % h;
        return p.rgb[level][(size_t(yy) * size_t(w) + size_t(xx)) * 3 + size_t(k)];
    };
    for (int k = 0; k < 3; ++k)
        out[k] = (1 - fy) * ((1 - fx) * at(ix, iy, k) + fx * at(ix + 1, iy, k)) +
                 fy * ((1 - fx) * at(ix, iy + 1, k) + fx * at(ix + 1, iy + 1, k));
}

int pow2_ceil(int x) {
    int n = 1;
    while (n < x) n *= 2;
    return n;
}

// The W1 fight covers 36x32 quads. Power-of-two rounding used to spend
// 2048 texels across it but only 1024 along Y, reducing all three layers
// to mip 1 before filtering. Keep the original 32 texels/quad everywhere
// and distribute the extra 1024 rows by the painted coverage above moss.
// Each 4-quad component stays affine, even on its simplified triangles.
// Return texel boundaries for both the mesh UVs and the inverse bake map.
std::vector<int> combat_terrain_rows(const TerrainActor& t) {
    constexpr int band = 4, minimum = 32, extra = 1024;
    if (t.level != "Chapter1_W1_VoT_05" || t.name != "Terrain_0" ||
        t.width != 37 || t.height != 33 || t.layers.empty() ||
        t.layers.back().info.texture_name != "MossGround01_DM") return {};
    for (const auto& s : t.sections)
        if (s.base_y % band || s.cells_y != band) return {};

    const auto& moss = t.layers.back().weight;
    if (moss.size() != size_t(t.width * t.height)) return {};
    std::vector<int> coverage(t.height);
    for (int y = 0; y < t.height; ++y)
        for (int x = 0; x < t.width; ++x)
            coverage[y] += 255 - moss[size_t(y * t.width + x)];
    // Integrate the bilinear weights over each row of quads.
    std::vector<int> prefix(t.height);
    for (int y = 1; y < t.height; ++y)
        prefix[y] = prefix[y - 1] + coverage[y - 1] + coverage[y];
    if (prefix.back() == 0) return {};

    std::vector<int> rows(t.height);
    constexpr int blocks = extra / (4 * band); // whole BC1 blocks per quad
    for (int y = band; y < t.height; y += band) {
        const int cumulative = (blocks * prefix[y] + prefix.back() / 2) / prefix.back();
        const int end = minimum * y + cumulative * (4 * band);
        const int step = (end - rows[y - band]) / band;
        for (int i = y - band + 1; i <= y; ++i) rows[i] = rows[i - 1] + step;
    }
    return rows;
}

// Writes a generated texture beside the source textures. An existing entry
// (possibly a symlink into a shared pack) is removed first, never written through.
bool write_generated_texture(const std::string& dir, const TextureData& tex, std::string* why) {
    const std::string path = dir + "/" + tex.name + ".vtex";
    std::error_code ec;
    std::filesystem::remove(path, ec);
    return write_vita_texture(tex, path, why);
}

// The two river materials reference a BC1 diffuse and a G8 noise map.
// The opacity expression was stripped. Approximate the fraction of light
// transmitted through the water with the raw G8 sample (straight alpha).
// Bake it once into the existing color sample so the GPU needs no extra
// texture unit. The waterfall lip shares the color but stays depth-writing.
bool bake_river_texture(const Options& opt, const std::string& diffuse, const std::string& noise,
                        const std::string& name, std::string* why) {
    TextureData color, mask;
    if (!read_vita_texture(diffuse, &color, why) || !read_vita_texture(noise, &mask, why)) return false;
    if (color.format != TextureFormat::DXT1 || mask.format != TextureFormat::G8 ||
        color.mips.size() != mask.mips.size() + 1 || mask.mips.empty()) {
        *why = "unexpected river color or noise format or mip count";
        return false;
    }
    for (size_t level = 0; level < color.mips.size(); ++level) {
        auto& m = color.mips[level];
        const auto& g = mask.mips[level ? level - 1 : 0];
        const int scale = level ? 1 : 2;
        const size_t blocks = size_t((m.width + 3) / 4) * size_t((m.height + 3) / 4);
        if (m.width != scale * g.width || m.height != scale * g.height ||
            g.data.size() != size_t(g.width) * size_t(g.height) || m.data.size() != blocks * 8) {
            *why = "incompatible river color and noise grids";
            return false;
        }
        std::vector<uint8_t> rgba;
        if (!decode_texture_mip(m, color.format, &rgba, why)) return false;
        std::vector<uint8_t> bc3(blocks * 16);
        size_t block = 0;
        for (int by = 0; by < m.height; by += 4)
            for (int bx = 0; bx < m.width; bx += 4, ++block) {
                uint8_t alpha[16], rgb[16][3];
                for (int i = 0; i < 16; ++i) {
                    const int x = std::min(bx + i % 4, m.width - 1);
                    const int y = std::min(by + i / 4, m.height - 1);
                    alpha[i] = 255 - g.data[size_t(y / scale) * g.width + x / scale];
                    std::memcpy(rgb[i], &rgba[4 * (size_t(y) * m.width + x)], 3);
                }
                auto* dst = bc3.data() + block * 16;
                encode_bc3_alpha(alpha, dst);
                const auto* src = m.data.data() + block * 8;
                // BC3 always uses the four-color palette. Only three-color
                // BC1 blocks need to be refitted for that representation.
                if ((src[0] | src[1] << 8) > (src[2] | src[3] << 8))
                    std::memcpy(dst + 8, src, 8);
                else
                    encode_bc1_block(rgb, dst + 8);
            }
        m.data = std::move(bc3);
        m.bulk_count = m.bulk_size = int32_t(m.data.size());
    }
    color.name = color.path = name;
    color.format = TextureFormat::DXT5;
    return write_generated_texture(opt.textures, color, why);
}

struct FloatPage {
    int w = 0, h = 0;
    std::vector<float> px;  // RGBA
};

bool load_float_page(const std::string& path, FloatPage* out, std::string* why) {
    TextureData tex;
    if (path.empty()) {
        *why = "lightmap page file missing";
        return false;
    }
    if (!read_vita_texture(path, &tex, why) || tex.mips.empty()) return false;
    if (tex.srgb) {
        *why = "lightmap coefficients must be linear";
        return false;
    }
    out->w = tex.mips[0].width;
    out->h = tex.mips[0].height;
    return decode_texture_mip_float(tex.mips[0], tex.format, &out->px, why);
}

// A TerrainComponent's FLightMap2D chart holds (TrueSectionSize + 2) quads of
// StaticLightingResolution texels plus one, the component grid starting one
// quad in: grid vertex q sits on page texel CoordinateBias * size + (q + 1) R.
// R is recovered from CoordinateScale and must agree across the actor. The
// seam test compares the two components' texels on every shared edge with
// the chart shifted by -R, -1, 0, +1 and +R texels: a misplaced grid shows as
// a clearly smaller error away from 0. It is a diagnostic; the layout is used
// as derived (shift 0).
struct TerrainLightLayout {
    int texels_per_quad = 0;
    int offset = 0;
    int shifts[5] = {0, 0, 0, 0, 0};
    double seam_error[5] = {0, 0, 0, 0, 0};
    size_t seam_samples = 0;
    size_t lit_sections = 0;
};

struct TerrainPages {
    std::map<std::string, FloatPage> pages;
    std::map<std::string, bool> directional_ok;
};

bool terrain_irradiance(const TerrainPages& pages, const TerrainSection& s, int r, int e,
                        int tx, int ty, float rgb[3]) {
    const std::string cname = names().str(s.lightmap.color->name);
    const FloatPage& c = pages.pages.at(cname);
    if (c.w <= 0 || c.h <= 0 || !std::isfinite(s.lightmap.uv_bias[0]) ||
        !std::isfinite(s.lightmap.uv_bias[1]))
        return false;
    const double bx = double(s.lightmap.uv_bias[0]) * c.w;
    const double by = double(s.lightmap.uv_bias[1]) * c.h;
    if (!(bx >= -1e6 && bx <= 1e6 && by >= -1e6 && by <= 1e6)) return false;
    const int px = int(std::lround(bx)) + r + e + tx;
    const int py = int(std::lround(by)) + r + e + ty;
    if (px < 0 || py < 0 || px >= c.w || py >= c.h) return false;
    float intensity = 1;
    if (s.lightmap.directional) {
        const std::string dname = names().str(s.lightmap.directional->name);
        auto it = pages.pages.find(dname);
        if (it != pages.pages.end() && it->second.w == c.w && it->second.h == c.h) {
            const float* d = &it->second.px[(size_t(py) * size_t(c.w) + size_t(px)) * 4];
            intensity = 0;
            for (int k = 0; k < 3; ++k) intensity += d[k] * (s.lightmap.directional_scale[k] / 3.0f);
        }
    }
    const float* a = &c.px[(size_t(py) * size_t(c.w) + size_t(px)) * 4];
    for (int k = 0; k < 3; ++k) rgb[k] = a[k] * s.lightmap.color_scale[k] * intensity;
    return true;
}

bool terrain_light_layout(const Options& opt, const TerrainActor& t, TerrainPages* pages,
                          TerrainLightLayout* out, std::string* why) {
    int r = 0;
    for (const TerrainSection& s : t.sections) {
        if (!s.lit) continue;
        const std::string cname = names().str(s.lightmap.color->name);
        if (!pages->pages.count(cname)) {
            FloatPage page;
            if (!load_float_page(texture_path(opt, cname), &page, why)) {
                *why = cname + ": " + *why;
                return false;
            }
            pages->pages.emplace(cname, std::move(page));
        }
        if (s.lightmap.directional) {
            const std::string dname = names().str(s.lightmap.directional->name);
            if (!pages->pages.count(dname)) {
                FloatPage page;
                std::string ignored;
                if (load_float_page(texture_path(opt, dname), &page, &ignored))
                    pages->pages.emplace(dname, std::move(page));
            }
        }
        const FloatPage& c = pages->pages.at(cname);
        if (c.w <= 0 || c.h <= 0 || !std::isfinite(s.lightmap.uv_scale[0]) ||
            !std::isfinite(s.lightmap.uv_scale[1]) || !std::isfinite(s.lightmap.uv_bias[0]) ||
            !std::isfinite(s.lightmap.uv_bias[1])) {
            *why = "nonfinite lightmap scale or bias";
            return false;
        }
        const double rx = (double(s.lightmap.uv_scale[0]) * c.w - 1) / (s.cells_x + 2);
        const double ry = (double(s.lightmap.uv_scale[1]) * c.h - 1) / (s.cells_y + 2);
        if (!std::isfinite(rx) || !std::isfinite(ry) || rx < 0.5 || rx > 1024.0 || ry < 0.5 || ry > 1024.0) {
            *why = "lightmap resolution out of range";
            return false;
        }
        const int rr = int(std::lround(rx));
        if (rr < 1 || std::fabs(rx - rr) > 0.1 || std::fabs(ry - rr) > 0.1 || (r && rr != r)) {
            *why = "lightmap chart is not (sections + 2) quads of one resolution";
            return false;
        }
        r = rr;
        ++out->lit_sections;
    }
    if (!r) {
        *why = "no lit component";
        return false;
    }
    out->texels_per_quad = r;
    const int shifts[5] = {-r, -1, 0, 1, r};
    for (int si = 0; si < 5; ++si) {
        const int e = shifts[si];
        out->shifts[si] = e;
        double sum = 0;
        size_t n = 0;
        for (const TerrainSection& a : t.sections)
            for (const TerrainSection& b : t.sections) {
                if (!a.lit || !b.lit || &a == &b) continue;
                float va[3], vb[3];
                if (a.base_y == b.base_y && a.cells_y == b.cells_y && a.base_x + a.cells_x == b.base_x) {
                    for (int ty = 0; ty <= a.cells_y * r; ++ty)
                        if (terrain_irradiance(*pages, a, r, e, a.cells_x * r, ty, va) &&
                            terrain_irradiance(*pages, b, r, e, 0, ty, vb)) {
                            for (int k = 0; k < 3; ++k) sum += std::fabs(double(va[k]) - vb[k]);
                            ++n;
                        }
                } else if (a.base_x == b.base_x && a.cells_x == b.cells_x &&
                           a.base_y + a.cells_y == b.base_y) {
                    for (int tx = 0; tx <= a.cells_x * r; ++tx)
                        if (terrain_irradiance(*pages, a, r, e, tx, a.cells_y * r, va) &&
                            terrain_irradiance(*pages, b, r, e, tx, 0, vb)) {
                            for (int k = 0; k < 3; ++k) sum += std::fabs(double(va[k]) - vb[k]);
                            ++n;
                        }
                }
            }
        out->seam_error[si] = n ? sum / (3.0 * double(n)) : 0;
        if (e == 0) out->seam_samples = n;
    }
    out->offset = 0;
    return true;
}

// The actor's lighting resampled onto one grid-aligned chart (R texels per
// quad, one texel per grid vertex at the edges): linear irradiance in
// RGBA16F, shared seam texels averaged, texels of unlit components filled
// from their lit neighbours. The bake then treats it as one chart with unit
// scales, so the whole actor stays one draw.
bool build_terrain_irradiance(const TerrainActor& t, const TerrainPages& pages,
                              const TerrainLightLayout& layout, const std::string& name,
                              TextureData* out, size_t* filled, std::string* why) {
    const int r = layout.texels_per_quad;
    const int w = (t.width - 1) * r + 1, h = (t.height - 1) * r + 1;
    if (w > 4096 || h > 4096) {
        *why = "terrain lightmap chart exceeds 4096";
        return false;
    }
    std::vector<float> sum(size_t(w) * size_t(h) * 3, 0.f);
    std::vector<int> count(size_t(w) * size_t(h), 0);
    for (const TerrainSection& s : t.sections) {
        if (!s.lit) continue;
        for (int ty = 0; ty <= s.cells_y * r; ++ty)
            for (int tx = 0; tx <= s.cells_x * r; ++tx) {
                float rgb[3];
                if (!terrain_irradiance(pages, s, r, layout.offset, tx, ty, rgb)) {
                    *why = "terrain chart reads outside its lightmap page";
                    return false;
                }
                const size_t at = size_t(s.base_y * r + ty) * size_t(w) + size_t(s.base_x * r + tx);
                for (int k = 0; k < 3; ++k) sum[at * 3 + size_t(k)] += rgb[k];
                ++count[at];
            }
    }
    std::vector<float> rgb(sum.size(), 0.f);
    std::vector<uint8_t> known(count.size(), 0);
    for (size_t i = 0; i < count.size(); ++i)
        if (count[i]) {
            known[i] = 1;
            for (int k = 0; k < 3; ++k) rgb[i * 3 + size_t(k)] = sum[i * 3 + size_t(k)] / float(count[i]);
        }
    *filled = 0;
    for (bool progress = true; progress;) {
        progress = false;
        std::vector<uint8_t> next = known;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                if (known[i]) continue;
                float acc[3] = {0, 0, 0};
                int n = 0;
                const int dx[4] = {-1, 1, 0, 0}, dy[4] = {0, 0, -1, 1};
                for (int k = 0; k < 4; ++k) {
                    const int xx = x + dx[k], yy = y + dy[k];
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                    const size_t j = size_t(yy) * size_t(w) + size_t(xx);
                    if (!known[j]) continue;
                    for (int c = 0; c < 3; ++c) acc[c] += rgb[j * 3 + size_t(c)];
                    ++n;
                }
                if (!n) continue;
                for (int c = 0; c < 3; ++c) rgb[i * 3 + size_t(c)] = acc[c] / float(n);
                next[i] = 1;
                ++*filled;
                progress = true;
            }
        known.swap(next);
    }
    TextureData tex;
    tex.name = tex.path = name;
    tex.class_name = "LightMapTexture2D";
    tex.format = TextureFormat::RGBA16F;
    tex.width = w;
    tex.height = h;
    tex.srgb = false;
    tex.tfc_name = "None";
    TextureMip mip;
    mip.width = w;
    mip.height = h;
    mip.data.resize(size_t(w) * size_t(h) * 8);
    for (size_t i = 0; i < size_t(w) * size_t(h); ++i)
        for (int k = 0; k < 4; ++k) {
            const uint16_t half = float_to_half(k < 3 ? rgb[i * 3 + size_t(k)] : 1.0f);
            mip.data[i * 8 + size_t(k) * 2] = uint8_t(half & 0xFF);
            mip.data[i * 8 + size_t(k) * 2 + 1] = uint8_t(half >> 8);
        }
    mip.bulk_count = mip.bulk_size = int32_t(mip.data.size());
    tex.mips.push_back(std::move(mip));
    *out = std::move(tex);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--packages") opt.packages = next();
        else if (a == "--scene") opt.scene = next();
        else if (a == "--preview") opt.preview = next();
        else if (a == "--textures") opt.textures = next();
        else if (a == "--alice-textures") opt.alice_textures = next();
        else if (a == "--views") opt.views = std::stoi(next());
        else if (a == "--camera" && i + 6 < argc) {
            for (int k = 0; k < 3; ++k) opt.cam_eye[k] = std::stof(next());
            opt.cam_yaw = std::stof(next());
            opt.cam_pitch = std::stof(next());
            opt.cam_hfov = std::stof(next());
            opt.camera = true;
        } else if (a == "--camera-name") opt.cam_name = next();
        else if (a == "--npc") opt.npc_dir = next();
        else if (a == "--npc-time") opt.npc_time = std::stof(next());
        else if (a == "--width") opt.width = std::stoi(next());
        else if (a == "--height") opt.height = std::stoi(next());
        else if (a == "--no-obj") opt.obj = false;
        else if (a == "--lightmap-format") {
            opt.lightmap_format=next();
            if(opt.lightmap_format!="rgb9e5" && opt.lightmap_format!="rgb9e5_mip")
                throw std::runtime_error("lightmap format must be rgb9e5 or rgb9e5_mip");
        }
        else if (a == "--preview-textures") opt.preview_textures=next();
        else if (a == "--preview-lightmap-encoding") {
            opt.preview_lightmap_encoding=next();
            if(opt.preview_lightmap_encoding!="dxt1_range32" && opt.preview_lightmap_encoding!="dxt5_rgbm32")
                throw std::runtime_error("unknown preview lightmap encoding");
        }
        else if (a == "--bake-irradiance") opt.bake_irradiance = true;
        else if (a == "--irradiance-divisor") opt.irradiance_divisor = std::stoi(next());
        else if (a == "--probe-bounds" && i + 6 < argc) {
            for (float& v : opt.probe_min) v = std::stof(next());
            for (float& v : opt.probe_max) v = std::stof(next());
            for (int k = 0; k < 3; ++k) {
                const float span = opt.probe_max[k] - opt.probe_min[k];
                if (!std::isfinite(span) || span <= 0.0f) {
                    std::fprintf(stderr, "expected --probe-bounds minX minY minZ maxX maxY maxZ\n");
                    return 1;
                }
            }
            opt.limit_probes = true;
        }
        else if (a == "--irradiance-samples") opt.irradiance_samples = std::stoi(next());
        else if (a == "--irradiance-textures") opt.irradiance_textures = next();
        else if (a == "--lighting-reference") opt.lighting_reference = true;
        else if (a == "--lighting-reference-batch") opt.lighting_reference_batch = true;
        else if (a == "--lighting-before") opt.lighting_before = true;
        else if (a == "--character-unlit") opt.character_unlit = true;
        else if (a == "--grade-mode") opt.grade_mode = next();
        else if (a == "--display-gamma") {
            const std::string value = next();
            char* end = nullptr;
            const float g = std::strtof(value.c_str(), &end);
            if (end == value.c_str() || *end || !(g >= 1.f && g <= 4.f))
                throw std::runtime_error("display gamma must be in [1,4]");
            opt.display_gamma = g;
        }
        else if (a == "--grade-before") opt.grade_before = true;
        else if (a == "--no-render") opt.render = false;
        else if (a == "--level") opt.levels.push_back(next());
        else if (a == "--scene-name") opt.scene_name = next();
        else if (a == "--render-owners") preview_owners = true;
        else if (a == "--render-cull") {
            preview_cull = next();
            if (preview_cull != "none" && preview_cull != "positive" && preview_cull != "negative") return 2;
        }
        else if (a == "--census") opt.census = next();
        else if (a == "--source-map") opt.source_map = next();
        else if (a == "--no-terrain") opt.terrain = false;
        else if (a == "--ps3") opt.ps3 = true;
        else if (a == "--no-material-recovery") opt.material_recovery = false;
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }

    if (opt.ps3 && !ps3_texture_support()) {
        std::fprintf(stderr, "CookedPS3 requires host zlib support\n");
        return 2;
    }
    const std::vector<std::string> levels =
        opt.levels.empty() ? std::vector<std::string>{"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"}
                           : opt.levels;
    const auto t0 = std::chrono::steady_clock::now();
    Linker lk;
    int packages = 0;
    for (const char* name : kBasePackages) {
        const std::string path = opt.packages + "/" + name + ".upk";
        if (!file_exists(path)) continue;
        std::string err;
        auto p = Package::load_file(path, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
        ++packages;
    }
    for (const std::string& name : levels) {
        std::string err;
        auto p = Package::load_file(opt.packages + "/" + name + ".upk", Package::Mode::kWhole, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
        ++packages;
    }
    lk.link();
    InstanceStats inst;
    instantiate_all(lk, &inst);
    const auto t1 = std::chrono::steady_clock::now();
    std::printf("packages %d; load/link/instantiate %.1f ms; link errors %zu\n", packages,
                std::chrono::duration<double, std::milli>(t1 - t0).count(), lk.errors().size());

    std::unordered_set<std::string> level_set(levels.begin(), levels.end());
    Stats stats;
    Scene scene;
    SlotTable slots;
    std::unordered_map<Object*, RenderMesh> mesh_cache;
    std::unordered_map<Object*, MaterialInfo> material_cache;
    std::unordered_set<Object*> materials_seen;
    std::FILE* census = nullptr;
    int census_rows = 0;
    if (!opt.census.empty()) {
        census = std::fopen(opt.census.c_str(), "wb");
        if (!census) {
            std::fprintf(stderr, "census: cannot write %s\n", opt.census.c_str());
            return 1;
        }
        std::fprintf(census,
                     "level,owner,component,source,material,texture,blend,two_sided,tris,"
                     "minx,miny,minz,maxx,maxy,maxz,slot,cull,determinant\n");
    }

    std::unordered_set<Object*> recovered_materials;
    auto material_for = [&](Object* material) -> MaterialInfo {
        if (!material) return MaterialInfo();
        auto it = material_cache.find(material);
        if (it != material_cache.end()) return it->second;
        MaterialInfo info = resolve_material(lk, material);
        if (opt.material_recovery && info.unresolved && info.texture_name.empty() &&
            !skip_material(info.name) && recover_material_texture(lk, material, &info)) {
            recovered_materials.insert(material);
            std::printf("material recovered: %s -> %s (%s%s)\n", info.name.c_str(),
                        info.texture_name.c_str(), blend_name(info.blend),
                        info.two_sided ? ", two-sided" : "");
        }
        if (Object* mask = lightbeam_falloff(info)) {
            const std::string name = names().str(mask->name);
            if (!texture_path(opt, name).empty()) {
                info.texture = mask;
                info.texture_name = name;
                info.rule = "instance FalloffTexture03";
                info.blend = MaterialBlend::Additive;
                info.unresolved = false;
            }
        }
        // The window rain shafts sample the G8 Noise_Clouds_A mask in the
        // parent material's opacity chain; the colour texture picker has only
        // that texture to work with, so the cooked translucent blend would
        // draw an opaque grey sheet. They are light shafts: add them.
        if (info.texture_name == "Noise_Clouds_A") info.blend = MaterialBlend::Additive;
        if (materials_seen.insert(material).second) {
            ++stats.materials_unique;
            if (!info.unresolved) ++stats.materials_resolved;
        }
        material_cache.emplace(material, info);
        return info;
    };
    bool river_attempted = false, river_baked = false;
    const std::string river_texture = "W1_BloodAndWater";
    auto mesh_material = [&](Object* component, const RenderSection& section) {
        // VoT uses a paper plane for the river and generic white falls at
        // its lip. Each component selects the matching blood material. Both
        // expression lists expose only normals and a cube, so take the
        // diffuse from the compiled resource.
        if (!opt.material_recovery || !section.material || !component || !component->package ||
            component->package->name() != "Chapter1_W1_VoT_04") return material_for(section.material);
        const bool plane = section.material->name == names().make("TilingPaper_Mat");
        const bool falls = section.material->name == names().make("WaterFallBig_Mat");
        if (!plane && !falls) return material_for(section.material);
        const auto* overrides = prop_array(component, "Materials");
        const int32_t i = section.source_index;
        if (!overrides || !overrides->data || i < 0 || i >= overrides->num) return material_for(section.material);
        Object* water = reinterpret_cast<Object* const*>(overrides->data)[i];
        if (!water || water->name != names().make(plane ? "BloodAndWater_Mat" : "BloodWaterfall_Mat"))
            return material_for(section.material);
        MaterialInfo info = material_for(water);
        if (!recover_material_texture(lk, water, &info) || info.texture_name != "QMeatGround_DM")
            return material_for(section.material);
        const auto diffuse = texture_path(opt, info.texture_name);
        if (diffuse.empty()) return material_for(section.material);
        if (!river_attempted) {
            river_attempted = true;
            const auto noise = texture_path(opt, "Noise_Clouds_C");
            if (!noise.empty()) {
                std::string why;
                river_baked = bake_river_texture(opt, diffuse, noise, river_texture, &why);
                if (!river_baked) note(&stats, "river alpha unavailable: " + why);
            }
        }
        if (river_baked) info.texture_name = river_texture;
        if (falls || !river_baked) info.blend = MaterialBlend::Opaque;
        return info;
    };
    std::unordered_set<std::string> missing_textures;
    std::unordered_map<std::string, host::SceneTextureAlpha> texture_alpha;
    auto texture_for = [&](MaterialInfo& info, std::string* texture) {
        *texture = info.texture_name;
        std::string path;
        if (!info.texture_name.empty()) {
            path = texture_path(opt, info.texture_name);
            if (path.empty()) {
                texture->clear();
                if (missing_textures.insert(info.texture_name).second) {
                    ++stats.texture_files_missing;
                    note(&stats, "texture file missing for " + info.texture_name);
                }
            }
        }
        auto read_alpha = [&] {
            if (path.empty()) return host::SceneTextureAlpha::Unavailable;
            auto cached = texture_alpha.find(path);
            if (cached != texture_alpha.end()) return cached->second;
            TextureData data;
            const auto alpha = read_vita_texture(path, &data, nullptr)
                                   ? host::scene_texture_alpha(data)
                                   : host::SceneTextureAlpha::Unavailable;
            texture_alpha.emplace(path, alpha);
            return alpha;
        };
        // A recovered translucent effect (water sheets, motes, stars) samples
        // one colour layer of a multi-texture graph. Drawn opaque or with
        // alpha 1 it would be a solid card: an opaque sample goes through the
        // attenuated additive pass, a sample with alpha keeps the translucent
        // blend, and an unreadable sample is omitted.
        if (recovered_materials.count(info.material) && info.blend == MaterialBlend::Translucent) {
            const auto alpha = read_alpha();
            if (alpha == host::SceneTextureAlpha::Unavailable) return false;
            if (alpha == host::SceneTextureAlpha::Opaque) info.blend = MaterialBlend::Additive;
            return true;
        }
        const auto blend = host::classify_scene_blend(info, read_alpha);
        info.blend = blend.mode;
        return blend.draw;
    };

    // Lightmap table: one entry per distinct cooked FLightMap2D binding. The
    // colour texture (NormalizedAverageColor) is the one the level pass
    // multiplies; the directional texture is carried for the record.
    std::unordered_map<Object*, int32_t> lightmap_cache;
    // Atlas textures/colour scales are shared by draw batches, but every
    // component owns a different chart rectangle. Keep its UV transform even
    // when the table index is reused.
    std::unordered_map<Object*, LightMapBinding> component_lightmaps;
    auto lightmap_for = [&](Object* component) -> int32_t {
        auto cached = lightmap_cache.find(component);
        if (cached != lightmap_cache.end()) return cached->second;
        LightMapBinding bind;
        std::string why;
        int32_t id = -1;
        if (read_static_mesh_component_lightmap(lk, component, &bind, &why) && bind.valid) {
            ++stats.lightmapped_components;
            const std::string color_name = names().str(bind.color->name);
            const std::string dir_name =
                bind.directional ? names().str(bind.directional->name) : std::string();
            const bool color_ok = !texture_path(opt, color_name).empty();
            const bool dir_ok = !dir_name.empty() && !texture_path(opt, dir_name).empty();
            if (!color_ok) {
                note(&stats, "lightmap texture missing for " + color_name);
            } else {
                component_lightmaps.emplace(component, bind);
                std::string key = color_name;
                key += "|" + dir_name;
                if(opt.bake_irradiance)key += "|chart:"+component->path();
                key.append(reinterpret_cast<const char*>(bind.color_scale), sizeof bind.color_scale);
                if (!opt.lighting_before)
                    key.append(reinterpret_cast<const char*>(bind.directional_scale), sizeof bind.directional_scale);
                // The UV transform is baked into the scene vertices, so two
                // components can share one table entry (and one draw) when
                // both textures and both scale vectors agree.
                auto it = scene.lightmap_keys.find(key);
                if (it != scene.lightmap_keys.end()) {
                    id = it->second;
                } else {
                    SceneLightmap lm;
                    lm.name = names().str(component->name);
                    lm.texture = color_name;
                    lm.directional_texture = dir_ok ? dir_name : std::string();
                    for (int k = 0; k < 3; ++k) lm.color_scale[k] = bind.color_scale[k];
                    for (int k = 0; k < 3; ++k)
                        lm.directional_scale[k] = bind.directional_scale[k];
                    lm.uv_scale[0] = bind.uv_scale[0];
                    lm.uv_scale[1] = bind.uv_scale[1];
                    lm.uv_bias[0] = bind.uv_bias[0];
                    lm.uv_bias[1] = bind.uv_bias[1];
                    lm.directional = !lm.directional_texture.empty();
                    id = int32_t(scene.lightmaps.size());
                    scene.lightmaps.push_back(lm);
                    scene.lightmap_keys[key] = id;
                }
            }
        } else {
            ++stats.lightmap_components_missing;
        }
        lightmap_cache.emplace(component, id);
        return id;
    };

    // BSP lightmaps: every level UModelComponent export holds the cooked
    // elements of one BSP zone. Each element is an inline FLightMap2D (the
    // packed page, both coefficient ScaleVectors and CoordinateScale/Bias)
    // followed by the model nodes it lights. The engine writes the node's
    // lightmap group coordinate into FVert's shadow-map coordinate, so the
    // draw's page UV is `stored_uv * CoordinateScale + CoordinateBias`.
    struct ComponentElements {
        Object* component = nullptr;
        std::string name;
        std::vector<BspNodeLightmap> elements;
    };
    std::vector<ComponentElements> component_elements;
    for (Object* o : lk.objects()) {
        if (!o || !o->package || !level_set.count(o->package->name())) continue;
        if (!class_named(o, "ModelComponent")) continue;
        ComponentElements ce;
        ce.component = o;
        ce.name = names().str(o->name);
        std::string why;
        if (read_model_component_lightmaps(lk, o, &ce.elements, &why) && !ce.elements.empty()) {
            component_elements.push_back(std::move(ce));
        } else {
            note(&stats, "model component without cooked lightmap elements: " + ce.name);
        }
    }

    // One scene lightmap record per (cooked binding, BSP surface). The engine
    // allocates one rectangle per surface inside the group's page, so the
    // surface is the chart identity.
    std::unordered_map<std::string, int32_t> bsp_lightmap_keys;
    auto bsp_lightmap_for = [&](const BspNodeLightmap& bind, int32_t surface) -> int32_t {
        const std::string color_name = bind.color ? names().str(bind.color->name) : std::string();
        const std::string dir_name =
            bind.directional ? names().str(bind.directional->name) : std::string();
        if (color_name.empty() || texture_path(opt, color_name).empty()) return -1;
        const bool dir_ok = !dir_name.empty() && !texture_path(opt, dir_name).empty();
        std::string key = color_name;
        key += "|" + dir_name;
        key += "|bsp:" + std::to_string(surface);
        key.append(reinterpret_cast<const char*>(bind.color_scale), sizeof bind.color_scale);
        key.append(reinterpret_cast<const char*>(bind.directional_scale),
                   sizeof bind.directional_scale);
        key.append(reinterpret_cast<const char*>(bind.uv_scale), sizeof bind.uv_scale);
        key.append(reinterpret_cast<const char*>(bind.uv_bias), sizeof bind.uv_bias);
        auto it = bsp_lightmap_keys.find(key);
        if (it != bsp_lightmap_keys.end()) return it->second;
        SceneLightmap lm;
        lm.name = "BSP surface " + std::to_string(surface);
        lm.texture = color_name;
        lm.directional_texture = dir_ok ? dir_name : std::string();
        for (int k = 0; k < 3; ++k) lm.color_scale[k] = bind.color_scale[k];
        for (int k = 0; k < 3; ++k) lm.directional_scale[k] = bind.directional_scale[k];
        lm.uv_scale[0] = bind.uv_scale[0];
        lm.uv_scale[1] = bind.uv_scale[1];
        lm.uv_bias[0] = bind.uv_bias[0];
        lm.uv_bias[1] = bind.uv_bias[1];
        lm.directional = !lm.directional_texture.empty();
        const int32_t id = int32_t(scene.lightmaps.size());
        scene.lightmaps.push_back(lm);
        bsp_lightmap_keys[key] = id;
        return id;
    };

    // 1. BSP of the level model(s).
    Object* level_model = nullptr;
    for (Object* o : lk.objects()) {
        if (!o || !o->package || !level_set.count(o->package->name())) continue;
        if (class_named(o, "Model") && o->outer && class_named(o->outer, "Level")) {
            BspMesh bsp;
            std::string err;
            if (!load_bsp(lk, o, &bsp, &err)) {
                ++stats.failures["bsp parse"];
                note(&stats, "BSP parse failed: " + err);
                continue;
            }
            shift_bsp_uv(bsp);
            ++stats.bsp_models;
            stats.bsp_triangles += int(bsp.triangles);
            stats.bsp_nodes += int(bsp.nodes);
            stats.bsp_surfaces += int(bsp.surfaces);
            if (!level_model) level_model = o;
            if (bsp.triangles == 0) continue;
            // The level's ModelComponent elements list global node indices.
            // Keep only elements whose material is one of this model's BSP
            // surfaces and whose nodes exist in this model, so a brush model's
            // node numbering cannot take another model's binding.
            std::unordered_set<Object*> model_materials;
            for (const BspDraw& bd : bsp.draws)
                if (bd.material) model_materials.insert(bd.material);
            std::unordered_map<int32_t, BspNodeLightmap> node_lightmap;
            for (const ComponentElements& ce : component_elements) {
                for (const BspNodeLightmap& e : ce.elements) {
                    if (!e.valid || e.node < 0 || size_t(e.node) >= bsp.nodes) continue;
                    if (e.material && !model_materials.count(e.material)) continue;
                    node_lightmap.emplace(e.node, e);
                }
            }
            for (const BspDraw& bd : bsp.draws) {
                MaterialInfo info = material_for(bd.material);
                if (skip_material(info.name) || info.name == "DefaultMaterial") {
                    ++stats.bsp_node_draws;
                    continue;
                }
                // PF_TwoSided = 0x100 in UE3 PolyFlags.
                if (bd.poly_flags & 0x100) info.two_sided = true;
                std::string texture;
                if (!texture_for(info, &texture)) continue;
                std::string name = info.name.empty() ? "BSP" : info.name;
                ++stats.bsp_node_draws;
                if (!texture.empty()) {
                    ++stats.bsp_node_draws_resolved;
                    stats.bsp_triangles_resolved += int(bd.index_count / 3);
                }
                const BspNodeLightmap* bind = nullptr;
                auto lit = node_lightmap.find(bd.node);
                if (lit != node_lightmap.end()) bind = &lit->second;
                int32_t lightmap = -1;
                if (bind) lightmap = bsp_lightmap_for(*bind, bd.surface);
                Slot& slot = get_slot(&slots, &scene, info, texture, name, 1, lightmap);
                const Box3 box = bsp_draw_bounds(bsp, bd);
                const uint32_t tris = bd.index_count / 3;
                if (!add_bsp_draw(&slot, &scene, bsp, bd, 1, info.uv_scale, bind, o->package->name())) {
                    ++stats.failures["bsp draw"];
                } else {
                    ++stats.bsp_draws;
                    if (lightmap >= 0) {
                        ++stats.bsp_lightmapped_draws;
                        stats.bsp_lightmapped_triangles += int(tris);
                    } else {
                        stats.unlit_draws["bsp  " + info.name] += int(tris);
                    }
                    census_row(census, o->package ? o->package->name().c_str() : "",
                               o->path(), "bsp", "bsp", info, texture, slot.material_id, box,
                               tris, 0.f);
                    ++census_rows;
                }
            }
            std::printf("bsp %s: %zu nodes, %zu surfaces, %zu triangles; "
                        "%zu node bindings from %zu model components\n",
                        names().str(o->name).c_str(), bsp.nodes, bsp.surfaces, bsp.triangles,
                        node_lightmap.size(), component_elements.size());
        }
    }
    if (!level_model) note(&stats, "no level BSP model found");

    // 2. Static mesh instances from collection actors and standalone components.
    std::unordered_set<Object*> collection_components;
    for (Object* o : lk.objects()) {
        if (!o || !o->package || !level_set.count(o->package->name())) continue;
        if (!class_named(o, "StaticMeshCollectionActor")) continue;
        ScriptArray* comps = prop_array(o, "StaticMeshComponents");
        if (!comps || !comps->data || comps->num <= 0) continue;
        std::vector<float> matrices;
        const size_t matrix_count = collision_collection_matrices(o, &matrices);
        if (matrix_count < size_t(comps->num)) {
            ++stats.failures["collection matrices"];
            continue;
        }
        Object* const* items = reinterpret_cast<Object* const*>(comps->data);
        for (int32_t i = 0; i < comps->num; ++i) {
            Object* comp = items[i];
            if (!comp) continue;
            collection_components.insert(comp);
            Object* mesh_obj = prop_object(comp, "StaticMesh");
            if (!mesh_obj) {
                ++stats.instances_missing;
                continue;
            }
            if (prop_bool(comp, "HiddenGame", false)) continue;
            RenderMesh& mesh = mesh_cache[mesh_obj];
            if (!mesh.ok) {
                std::string err;
                mesh.name = names().str(mesh_obj->name);
                if (!load_static_mesh(lk, mesh_obj, &mesh, &err)) {
                    ++stats.meshes_failed;
                    ++stats.failures["mesh parse: " + err];
                    continue;
                }
                ++stats.meshes_loaded;
            }
            const Vec3 scale = prop_vec(comp, "Scale3D", v3(1, 1, 1));
            const float* m = &matrices[size_t(i) * 16];
            const int32_t lightmap = lightmap_for(comp);
            ++stats.instances;
            for (const RenderSection& section : mesh.sections) {
                ++stats.sections;
                if (!section.material) {
                    ++stats.sections_no_material;
                    continue;
                }
                MaterialInfo info = mesh_material(comp, section);
                if (skip_material(info.name)) continue;
                if (info.unresolved && info.texture_name.empty()) continue;
                std::string texture;
                if (!texture_for(info, &texture)) continue;
                if (!texture.empty()) ++stats.sections_resolved;
                Slot& slot = get_slot(&slots, &scene, info, texture,
                                      info.name.empty() ? "mesh" : info.name, 0, lightmap);
                const LightMapBinding* lightmap_entry =
                    lightmap >= 0 ? &component_lightmaps.at(comp) : nullptr;
                const Box3 box = mesh_section_bounds(mesh, section, m, scale);
                const uint32_t tris = std::min<uint32_t>(
                                          section.index_count,
                                          uint32_t(mesh.indices.size() - section.first_index)) /
                                      3;
                if (!add_mesh_section(&slot, &scene, mesh, section, m, scale, 0,
                                      lightmap_entry, info.uv_scale, comp->package->name())) {
                    ++stats.failures["mesh section"];
                } else {
                    ++stats.sections_drawn;
                    if (lightmap < 0) stats.unlit_draws["mesh " + info.name] += int(tris);
                    float cull = prop_float(comp, "CullDistance", 0.f);
                    if (cull <= 0.f) cull = prop_float(comp, "MaxDrawDistance", 0.f);
                    census_row(census, comp->package ? comp->package->name().c_str() : "",
                               o->path(), comp->path(), "mesh", info, texture,
                               slot.material_id, box, tris, cull, mesh_transform_determinant(m, scale));
                    ++census_rows;
                }
            }
        }
    }
    for (Object* o : lk.objects()) {
        if (!o || !o->package || !level_set.count(o->package->name())) continue;
        if (!class_named(o, "StaticMeshComponent")) continue;
        if (collection_components.count(o)) continue;
        Object* mesh_obj = prop_object(o, "StaticMesh");
        if (!mesh_obj) {
            ++stats.instances_missing;
            continue;
        }
        if (prop_bool(o, "HiddenGame", false) && !scene_binding_target(o)) continue;
        RenderMesh& mesh = mesh_cache[mesh_obj];
        if (!mesh.ok) {
            std::string err;
            mesh.name = names().str(mesh_obj->name);
            if (!load_static_mesh(lk, mesh_obj, &mesh, &err)) {
                ++stats.meshes_failed;
                ++stats.failures["mesh parse: " + err];
                continue;
            }
            ++stats.meshes_loaded;
        }
        float matrix[16];
        float actor_scale[3];
        collision_actor_transform(o->outer, matrix, actor_scale);
        const Vec3 comp_scale = prop_vec(o, "Scale3D", v3(1, 1, 1));
        const Vec3 scale = v3(actor_scale[0] * comp_scale.x, actor_scale[1] * comp_scale.y,
                              actor_scale[2] * comp_scale.z);
        int32_t binding = -1;
        SceneBinding bind;
        if (capture_scene_binding(o, &bind)) {
            binding = int32_t(scene.bindings.size()); scene.bindings.push_back(bind);
            std::printf("binding %d: %s component %s level %s pose %.2f %.2f %.2f hidden %d\n",
                binding, bind.actor.c_str(), bind.component.c_str(), bind.level.c_str(),
                double(bind.baked_actor[12]), double(bind.baked_actor[13]), double(bind.baked_actor[14]),
                int(prop_bool(o->outer, "bHidden", false)));
        }
        if (scene_binding_target(o) && binding < 0) {
            std::fprintf(stderr, "unsupported door component/parent pose\n"); return 4;
        }
        const int32_t lightmap = lightmap_for(o);
        ++stats.instances;
        for (const RenderSection& section : mesh.sections) {
            ++stats.sections;
            if (!section.material) {
                ++stats.sections_no_material;
                continue;
            }
            MaterialInfo info = mesh_material(o, section);
            if (skip_material(info.name)) continue;
            if (info.unresolved && info.texture_name.empty()) continue;
            std::string texture;
            if (!texture_for(info, &texture)) continue;
            if (!texture.empty()) ++stats.sections_resolved;
            Slot& slot = get_slot(&slots, &scene, info, texture,
                                  info.name.empty() ? "mesh" : info.name, 0, lightmap, binding);
            const LightMapBinding* lightmap_entry =
                lightmap >= 0 ? &component_lightmaps.at(o) : nullptr;
            const Box3 box = mesh_section_bounds(mesh, section, matrix, scale);
            const uint32_t tris = std::min<uint32_t>(
                                      section.index_count,
                                      uint32_t(mesh.indices.size() - section.first_index)) /
                                  3;
            if (!add_mesh_section(&slot, &scene, mesh, section, matrix, scale, 0,
                                  lightmap_entry, info.uv_scale, o->package->name())) {
                ++stats.failures["mesh section"];
            } else {
                ++stats.sections_drawn;
                if (lightmap < 0) stats.unlit_draws["mesh " + info.name] += int(tris);
                float cull = prop_float(o, "CullDistance", 0.f);
                if (cull <= 0.f) cull = prop_float(o, "MaxDrawDistance", 0.f);
                census_row(census, o->package ? o->package->name().c_str() : "",
                           o->outer ? o->outer->path() : std::string(), o->path(), "mesh", info,
                           texture, slot.material_id, box, tris, cull, mesh_transform_determinant(matrix, scale));
                ++census_rows;
            }
        }
    }

    // 2b. Terrain actors: the cooked collision grid with its authored holes and
    //     diagonals, one composited albedo and one lightmap chart per actor.
    struct TerrainTotals {
        int actors = 0, components = 0, components_drawn = 0, layers = 0;
        uint32_t quads = 0, tris = 0, hole_cells = 0, flipped = 0, vertices = 0;
        size_t albedo_bytes = 0, lightmap_texels = 0;
        float seam_delta = 0;
    } terrain_totals;
    if (opt.terrain) {
        for (Object* actor : lk.objects()) {
            if (!actor || !actor->package || !level_set.count(actor->package->name())) continue;
            if (actor->export_index < 0 || !class_named(actor, "Terrain")) continue;
            TerrainActor t;
            std::string why;
            if (!decode_terrain_actor(lk, actor, &t, &why)) {
                ++stats.failures["terrain: " + why];
                continue;
            }
            const std::string label = t.level + "." + t.name;
            ScriptArray* comps = prop_array(actor, "TerrainComponents");
            Object* const* items = comps && comps->data ? reinterpret_cast<Object* const*>(comps->data) : nullptr;
            for (int32_t i = 0; items && i < comps->num; ++i) {
                if (!items[i] || !class_named(items[i], "TerrainComponent")) continue;
                TerrainSection s;
                if (!decode_terrain_section(lk, items[i], &s, &why)) {
                    ++stats.failures["terrain component: " + why];
                    continue;
                }
                if (s.cells_x >= t.width || s.base_x >= t.width - s.cells_x ||
                    s.cells_y >= t.height || s.base_y >= t.height - s.cells_y) {
                    ++stats.failures["terrain component: outside heightmap"];
                    continue;
                }
                for (int y = 0; y < s.cells_y; ++y)
                    for (int x = 0; x < s.cells_x; ++x) {
                        const uint8_t bits = alc3::terrain_cell_flags(
                            t.info.data(), uint32_t(t.width), uint32_t(s.base_x + x),
                            uint32_t(s.base_y + y), uint32_t(t.max_tess));
                        if (bits & alc3::kHole) ++terrain_totals.hole_cells;
                        else ++s.visible_cells;
                    }
                t.sections.push_back(std::move(s));
            }
            terrain_totals.components += int(t.sections.size());
            if (t.sections.empty()) continue;

            // Grid positions (cooked world space) and area-weighted smooth
            // normals over every visible cell of the actor.
            const size_t grid = size_t(t.width) * size_t(t.height);
            std::vector<Vec3> pos(grid, v3(0, 0, 0)), nrm(grid, v3(0, 0, 0));
            std::vector<uint8_t> have(grid, 0);
            for (const TerrainSection& s : t.sections)
                for (int y = 0; y <= s.cells_y; ++y)
                    for (int x = 0; x <= s.cells_x; ++x) {
                        const size_t g = size_t(s.base_y + y) * size_t(t.width) + size_t(s.base_x + x);
                        const Vec3& p = s.vertices[size_t(y) * size_t(s.cells_x + 1) + size_t(x)];
                        if (have[g]) terrain_totals.seam_delta = std::max(terrain_totals.seam_delta, length(sub(p, pos[g])));
                        else pos[g] = p;
                        have[g] = 1;
                    }
            auto corner = [&](int x, int y, int k) {
                return size_t(y + (k >> 1)) * size_t(t.width) + size_t(x + (k & 1));
            };
            auto cell_triangles = [&](int x, int y, size_t out[2][3]) {
                const uint8_t bits = alc3::terrain_cell_flags(t.info.data(), uint32_t(t.width),
                                                              uint32_t(x), uint32_t(y), uint32_t(t.max_tess));
                const int flip = (bits & alc3::kFlip) ? 1 : 0;
                for (int tri = 0; tri < 2; ++tri)
                    for (int k = 0; k < 3; ++k) out[tri][k] = corner(x, y, alc3::kTerrainCorners[flip][tri][k]);
                return bits;
            };
            for (const TerrainSection& s : t.sections)
                for (int y = s.base_y; y < s.base_y + s.cells_y; ++y)
                    for (int x = s.base_x; x < s.base_x + s.cells_x; ++x) {
                        size_t tri[2][3];
                        if (cell_triangles(x, y, tri) & alc3::kHole) continue;
                        for (auto& c : tri) {
                            Vec3 f = cross(sub(pos[c[1]], pos[c[0]]), sub(pos[c[2]], pos[c[0]]));
                            if (f.z < 0) f = mul(f, -1.f);  // terrain faces up
                            for (size_t k : c) nrm[k] = add(nrm[k], f);
                        }
                    }

            // Layers, top layer first: the weighted-material order of the
            // cooked weight maps (four materials per map, BGRA byte order).
            std::vector<int32_t> alpha_index;
            std::vector<Object*> setups;
            visit_struct_array(actor, "Layers", [&](Property* a, const uint8_t* e) {
                alpha_index.push_back(field_int(a, e, "AlphaMapIndex", -1));
                setups.push_back(field_object(a, e, "Setup"));
            });
            std::vector<int> layer_of;
            for (int l = int(setups.size()) - 1; l >= 0; --l) {
                if (!setups[size_t(l)]) continue;
                visit_struct_array(setups[size_t(l)], "Materials", [&](Property* a, const uint8_t* e) {
                    Object* tm = field_object(a, e, "Material");
                    if (!tm) return;
                    TerrainLayer layer;
                    layer.terrain_material = tm;
                    layer.info = material_for(prop_object(tm, "Material"));
                    layer.mapping_scale = prop_float(tm, "MappingScale", 1.f);
                    layer.mapping_rotation = prop_float(tm, "MappingRotation", 0.f);
                    layer.pan_u = prop_float(tm, "MappingPanU", 0.f);
                    layer.pan_v = prop_float(tm, "MappingPanV", 0.f);
                    if (!(layer.mapping_scale > 0.f)) layer.mapping_scale = 1.f;
                    t.layers.push_back(std::move(layer));
                    layer_of.push_back(l);
                });
            }
            const std::vector<std::vector<int>> formula = alpha_layer_weights(t, alpha_index);
            bool weights_ok = !t.layers.empty() && t.weight_maps.size() * 4 >= t.layers.size();
            if (weights_ok) {
                std::vector<std::vector<std::array<uint8_t, 4>>> decoded_maps;
                int ox = 0, oy = 0;
                if (!decode_weight_maps(t.weight_maps, t.width, t.height, opt.ps3, &decoded_maps, &ox, &oy, &why)) {
                    std::printf("terrain %s: weight maps: %s; using the alpha-map formula\n",
                                label.c_str(), why.c_str());
                    weights_ok = false;
                } else {
                    for (size_t m = 0; m < decoded_maps.size(); ++m) {
                        const auto& texels = decoded_maps[m];
                        std::printf("terrain %s: weight map %s %dx%d tile offset (%d,%d), weights sum to 255 at %zu samples\n",
                                    label.c_str(), names().str(t.weight_maps[m]->name).c_str(), t.width, t.height,
                                    ox, oy, texels.size());
                        for (size_t k = m * 4; k < std::min(t.layers.size(), m * 4 + 4); ++k) {
                            t.layers[k].weight.resize(texels.size());
                            for (size_t s = 0; s < texels.size(); ++s) t.layers[k].weight[s] = texels[s][k % 4];
                        }
                    }
                }
            }
            size_t mismatches = 0, compared = 0;
            for (size_t k = 0; k < t.layers.size(); ++k) {
                const auto& reference = formula[size_t(layer_of[k])];
                if (!weights_ok) {
                    t.layers[k].weight.resize(reference.size());
                    for (size_t s = 0; s < reference.size(); ++s) t.layers[k].weight[s] = uint8_t(reference[s]);
                    continue;
                }
                for (size_t s = 0; s < reference.size(); ++s) {
                    ++compared;
                    if (int(t.layers[k].weight[s]) != reference[s]) ++mismatches;
                }
            }
            if (weights_ok)
                std::printf("terrain %s: %zu layer weights, %zu of %zu differ from the alpha-map formula\n",
                            label.c_str(), t.layers.size(), mismatches, compared);

            // Offline albedo: every layer's diffuse at its terrain-local
            // mapping, blended in linear light by the bilinear weights.
            const int cells_w = t.width - 1, cells_h = t.height - 1;
            const auto rows = combat_terrain_rows(t);
            const int sx = std::clamp(pow2_ceil(cells_w * 32), 64, 2048);
            const int sy = rows.empty() ? std::clamp(pow2_ceil(cells_h * 32), 64, 2048) : rows.back();
            std::vector<float> sample_y(size_t(sy) * 2);
            int row = 0;
            for (int j = 0; j < sy * 2; ++j) {
                const float y = (float(j) + 0.5f) * 0.5f;
                if (rows.empty()) {
                    sample_y[j] = y / float(sy) * float(cells_h);
                } else {
                    while (y >= float(rows[row + 1])) ++row;
                    sample_y[j] = float(row) + (y - float(rows[row])) / float(rows[row + 1] - rows[row]);
                }
            }
            std::vector<float> albedo(size_t(sx) * size_t(sy) * 3, 0.f);
            {
                std::vector<LinearPyramid> pyramids(t.layers.size());
                std::vector<size_t> levels_used(t.layers.size(), 0);
                std::vector<bool> usable(t.layers.size(), false);
                for (size_t k = 0; k < t.layers.size(); ++k) {
                    TerrainLayer& layer = t.layers[k];
                    if (std::none_of(layer.weight.begin(), layer.weight.end(), [](uint8_t v) { return v != 0; }))
                        continue;
                    const MaterialInfo& info = layer.info;
                    const std::string path = info.texture_name.empty() ? std::string()
                                                                       : texture_path(opt, info.texture_name);
                    if (path.empty() || !load_linear_pyramid(path, &pyramids[k], &why)) {
                        ++stats.failures["terrain layer texture: " + (info.texture_name.empty() ? info.name : info.texture_name)];
                        if (!info.texture_name.empty() && missing_textures.insert(info.texture_name).second)
                            ++stats.texture_files_missing;
                        continue;
                    }
                    usable[k] = true;
                    ++terrain_totals.layers;
                    const float repeat_x = float(sx) / float(cells_w) * layer.mapping_scale;
                    const float repeat_y = float(sy) / float(cells_h) * layer.mapping_scale;
                    size_t level = 0;
                    while (level + 1 < pyramids[k].w.size() && float(pyramids[k].w[level]) > 2 * repeat_x &&
                           float(pyramids[k].h[level]) > 2 * repeat_y)
                        ++level;
                    levels_used[k] = level;
                    std::printf("terrain %s: layer %zu %s diffuse %s scale %.3g, source mip %zu (%dx%d)\n",
                                label.c_str(), k, info.name.c_str(), info.texture_name.c_str(),
                                double(layer.mapping_scale), level, pyramids[k].w[level], pyramids[k].h[level]);
                }
                for (int j = 0; j < sy; ++j)
                    for (int i = 0; i < sx; ++i) {
                        float acc[3] = {0, 0, 0};
                        for (int sub_y = 0; sub_y < 2; ++sub_y)
                            for (int sub_x = 0; sub_x < 2; ++sub_x) {
                                const float gx = (float(i) + (float(sub_x) + 0.5f) * 0.5f) / float(sx) * float(cells_w);
                                const float gy = sample_y[2 * j + sub_y];
                                const int x0 = std::min(int(gx), cells_w - 1), y0 = std::min(int(gy), cells_h - 1);
                                const float fx = gx - float(x0), fy = gy - float(y0);
                                const size_t s00 = size_t(y0) * size_t(t.width) + size_t(x0);
                                float total = 0, color[3] = {0, 0, 0};
                                for (size_t k = 0; k < t.layers.size(); ++k) {
                                    if (!usable[k]) continue;
                                    const auto& w = t.layers[k].weight;
                                    const float weight =
                                        ((1 - fx) * (1 - fy) * w[s00] + fx * (1 - fy) * w[s00 + 1] +
                                         (1 - fx) * fy * w[s00 + size_t(t.width)] + fx * fy * w[s00 + size_t(t.width) + 1]) / 255.f;
                                    if (weight <= 0) continue;
                                    const TerrainLayer& layer = t.layers[k];
                                    float u = gx / layer.mapping_scale, v = gy / layer.mapping_scale;
                                    if (layer.mapping_rotation != 0.f) {
                                        const float a = layer.mapping_rotation * 3.14159265f / 180.f;
                                        const float ru = u * std::cos(a) + v * std::sin(a);
                                        v = -u * std::sin(a) + v * std::cos(a);
                                        u = ru;
                                    }
                                    float c[3];
                                    sample_wrapped(pyramids[k], levels_used[k], u + layer.pan_u, v + layer.pan_v, c);
                                    for (int ch = 0; ch < 3; ++ch) color[ch] += weight * c[ch];
                                    total += weight;
                                }
                                for (int ch = 0; ch < 3; ++ch) acc[ch] += total > 0 ? color[ch] / total : 0.5f;
                            }
                        for (int ch = 0; ch < 3; ++ch)
                            albedo[(size_t(j) * size_t(sx) + size_t(i)) * 3 + size_t(ch)] = acc[ch] * 0.25f;
                    }
            }
            const std::string albedo_name = t.level + "_" + t.name + "_TerrainDM";
            const TextureData albedo_tex = encode_linear_bc1(albedo_name, std::move(albedo), sx, sy);
            if (!write_generated_texture(opt.textures, albedo_tex, &why)) {
                std::fprintf(stderr, "terrain albedo %s: %s\n", albedo_name.c_str(), why.c_str());
                return 1;
            }
            for (const TextureMip& mip : albedo_tex.mips) terrain_totals.albedo_bytes += mip.data.size();

            // Lighting: one RGBA16F chart per actor for the irradiance bake,
            // otherwise one record per cooked lightmap binding.
            TerrainPages pages;
            TerrainLightLayout layout;
            const bool lit = terrain_light_layout(opt, t, &pages, &layout, &why);
            if (!lit) {
                note(&stats, "terrain " + label + " unlit: " + why);
            } else {
                std::printf("terrain %s: lightmap %d texels/quad, %zu/%zu components lit, seam error "
                            "%.6f/%.6f/%.6f/%.6f/%.6f at shift %d/%d/0/%d/%d over %zu texels\n",
                            label.c_str(), layout.texels_per_quad, layout.lit_sections, t.sections.size(),
                            layout.seam_error[0], layout.seam_error[1], layout.seam_error[2],
                            layout.seam_error[3], layout.seam_error[4], layout.shifts[0], layout.shifts[1],
                            layout.shifts[3], layout.shifts[4], layout.seam_samples);
            }
            int32_t actor_lightmap = -1;
            int light_w = 0, light_h = 0;
            if (lit && opt.bake_irradiance) {
                TextureData chart;
                size_t filled = 0;
                const std::string chart_name = t.level + "_" + t.name + "_TerrainLM";
                if (!build_terrain_irradiance(t, pages, layout, chart_name, &chart, &filled, &why) ||
                    !write_generated_texture(opt.textures, chart, &why)) {
                    std::fprintf(stderr, "terrain lightmap %s: %s\n", chart_name.c_str(), why.c_str());
                    return 1;
                }
                light_w = chart.width;
                light_h = chart.height;
                terrain_totals.lightmap_texels += size_t(light_w) * size_t(light_h);
                std::printf("terrain %s: irradiance chart %dx%d, %zu texels filled from lit neighbours\n",
                            label.c_str(), light_w, light_h, filled);
                SceneLightmap lm;
                lm.name = t.name;
                lm.texture = chart_name;
                actor_lightmap = int32_t(scene.lightmaps.size());
                scene.lightmaps.push_back(lm);
                scene.lightmap_keys[chart_name] = actor_lightmap;
                ++stats.lightmapped_components;
            }
            auto section_lightmap = [&](const TerrainSection& s) -> int32_t {
                if (!lit || !s.lit) return -1;
                if (opt.bake_irradiance) return actor_lightmap;
                const std::string cname = names().str(s.lightmap.color->name);
                const std::string dname = s.lightmap.directional && pages.pages.count(names().str(s.lightmap.directional->name))
                                              ? names().str(s.lightmap.directional->name) : std::string();
                std::string key = cname + "|" + dname;
                key.append(reinterpret_cast<const char*>(s.lightmap.color_scale), sizeof s.lightmap.color_scale);
                if (!opt.lighting_before)
                    key.append(reinterpret_cast<const char*>(s.lightmap.directional_scale), sizeof s.lightmap.directional_scale);
                auto it = scene.lightmap_keys.find(key);
                if (it != scene.lightmap_keys.end()) return it->second;
                SceneLightmap lm;
                lm.name = names().str(s.component->name);
                lm.texture = cname;
                lm.directional_texture = dname;
                for (int k = 0; k < 3; ++k) {
                    lm.color_scale[k] = s.lightmap.color_scale[k];
                    lm.directional_scale[k] = s.lightmap.directional_scale[k];
                }
                for (int k = 0; k < 2; ++k) {
                    lm.uv_scale[k] = s.lightmap.uv_scale[k];
                    lm.uv_bias[k] = s.lightmap.uv_bias[k];
                }
                lm.directional = !dname.empty();
                const int32_t id = int32_t(scene.lightmaps.size());
                scene.lightmaps.push_back(lm);
                scene.lightmap_keys[key] = id;
                return id;
            };

            MaterialInfo info;
            info.name = label;
            info.class_name = "Terrain";
            info.texture_name = albedo_name;
            info.blend = MaterialBlend::Opaque;
            info.unresolved = false;
            info.rule = "terrain composite";
            Box3 box;
            uint32_t actor_tris = 0;
            int32_t slot_id = -1;
            for (const TerrainSection& s : t.sections) {
                if (!s.visible_cells) continue;
                const int32_t lightmap = section_lightmap(s);
                if (lightmap < 0) stats.unlit_draws["terrain " + label] += int(s.visible_cells * 2);
                Slot& slot = get_slot(&slots, &scene, info, albedo_name, label, 0, lightmap);
                slot_id = slot.material_id;
                const size_t verts = size_t(s.cells_x + 1) * size_t(s.cells_y + 1);
                if (verts > 65535) {
                    ++stats.failures["terrain component: exceeds 16-bit index range"];
                    continue;
                }
                if (slot.verts.size() + verts > 65535) flush_slot(&slot, &scene);
                const uint32_t first = uint32_t(slot.verts.size());
                const FloatPage* page = lightmap >= 0 && !opt.bake_irradiance
                                            ? &pages.pages.at(names().str(s.lightmap.color->name)) : nullptr;
                for (int y = 0; y <= s.cells_y; ++y)
                    for (int x = 0; x <= s.cells_x; ++x) {
                        const int gx = s.base_x + x, gy = s.base_y + y;
                        const size_t g = size_t(gy) * size_t(t.width) + size_t(gx);
                        RenderVertex v;
                        v.pos = s.vertices[size_t(y) * size_t(s.cells_x + 1) + size_t(x)];
                        v.normal = normalize(nrm[g]);
                        const size_t gl = size_t(gy) * size_t(t.width) + size_t(std::max(gx - 1, 0));
                        const size_t gr = size_t(gy) * size_t(t.width) + size_t(std::min(gx + 1, t.width - 1));
                        Vec3 tangent = sub(pos[gr], pos[gl]);
                        tangent = sub(tangent, mul(v.normal, dot(tangent, v.normal)));
                        v.tangent = normalize(tangent);
                        v.u = float(gx) / float(cells_w);
                        v.v = rows.empty() ? float(gy) / float(cells_h) : float(rows[gy]) / float(sy);
                        if (lightmap >= 0 && opt.bake_irradiance) {
                            v.u2 = (float(gx * layout.texels_per_quad) + 0.5f) / float(light_w);
                            v.v2 = (float(gy * layout.texels_per_quad) + 0.5f) / float(light_h);
                        } else if (page) {
                            const int r = layout.texels_per_quad, e = layout.offset;
                            v.u2 = (float(std::lround(double(s.lightmap.uv_bias[0]) * page->w) + r + e + x * r) + 0.5f) / float(page->w);
                            v.v2 = (float(std::lround(double(s.lightmap.uv_bias[1]) * page->h) + r + e + y * r) + 0.5f) / float(page->h);
                        }
                        box_grow(&box, v.pos);
                        slot.verts.push_back(v);
                    }
                for (int y = 0; y < s.cells_y; ++y)
                    for (int x = 0; x < s.cells_x; ++x) {
                        size_t tri[2][3];
                        const uint8_t bits = cell_triangles(s.base_x + x, s.base_y + y, tri);
                        if (bits & alc3::kHole) continue;
                        ++terrain_totals.quads;
                        if (bits & alc3::kFlip) ++terrain_totals.flipped;
                        for (auto& c : tri) {
                            uint16_t idx[3];
                            for (int k = 0; k < 3; ++k) {
                                const int cx = int(c[k] % size_t(t.width)) - s.base_x;
                                const int cy = int(c[k] / size_t(t.width)) - s.base_y;
                                idx[k] = uint16_t(first + uint32_t(cy * (s.cells_x + 1) + cx));
                            }
                            // Scene winding: upward-facing terrain triangles must have negative
                            // world-space cross.z so SCE_GXM_CULL_CW keeps them front-facing from
                            // above (matching static-mesh floors); smoothed normals stay for lighting.
                            const Vec3 f = cross(sub(slot.verts[idx[1]].pos, slot.verts[idx[0]].pos),
                                                 sub(slot.verts[idx[2]].pos, slot.verts[idx[0]].pos));
                            if (f.z > 0.f) {
                                std::swap(idx[1], idx[2]);
                            } else if (f.z == 0.f) {
                                const Vec3 n = add(add(slot.verts[idx[0]].normal, slot.verts[idx[1]].normal),
                                                   slot.verts[idx[2]].normal);
                                if (dot(f, n) > 0.f) std::swap(idx[1], idx[2]);
                            }
                            slot.idx.insert(slot.idx.end(), idx, idx + 3);
                            slot.levels.push_back(t.level);
                            ++actor_tris;
                        }
                    }
                terrain_totals.vertices += uint32_t(verts);
                ++terrain_totals.components_drawn;
            }
            terrain_totals.tris += actor_tris;
            ++terrain_totals.actors;
            census_row(census, t.level.c_str(), actor->path(), actor->path(), "terrain", info,
                       albedo_name, slot_id, box, actor_tris, 0.f);
            ++census_rows;
            std::printf("terrain %s: %dx%d, %d/%zu components drawn, %u tris, albedo %dx%d (%zu mips)\n",
                        label.c_str(), t.width, t.height,
                        int(std::count_if(t.sections.begin(), t.sections.end(),
                                          [](const TerrainSection& s) { return s.visible_cells > 0; })),
                        t.sections.size(), actor_tris, sx, sy, albedo_tex.mips.size());
        }
    }

    // 3. ModelComponents: inventory only; the level BSP above already draws
    //    the same model. Report the model each component references.
    int model_component_elements = 0;
    for (Object* o : lk.objects()) {
        if (!o || !o->package || !level_set.count(o->package->name())) continue;
        if (!class_named(o, "ModelComponent")) continue;
        ++stats.model_components;
        Object* model = prop_object(o, "Model");
        ScriptArray* elements = prop_array(o, "Elements");
        if (elements) model_component_elements += elements->num;
        std::printf("model component %s: model %s, elements %d\n",
                    names().str(o->name).c_str(),
                    model ? names().str(model->name).c_str() : "None",
                    elements ? elements->num : 0);
    }

    // 4. Flush every slot and finish the material table.
    for (Slot& slot : slots.slots) flush_slot(&slot, &scene);

    std::error_code ec;
    std::filesystem::create_directories(opt.scene, ec);
    const std::string scene_path = opt.scene + "/" + opt.scene_name + ".vsc";
    std::string err;
    // Character lighting probes (empty unless --bake-irradiance ran).
    vita::LightProbeGrid baked_probes;
    if(opt.bake_irradiance) {
        if(opt.irradiance_textures.empty())opt.irradiance_textures=opt.scene+"/textures";
        std::vector<IrradianceChart> charts(scene.lightmaps.size());
        std::vector<bool> used(scene.lightmaps.size(),false);
        for(size_t i=0;i<scene.lightmaps.size();++i) {
            const auto& lm=scene.lightmaps[i];auto& chart=charts[i];
            chart.color_texture=lm.texture;chart.direction_texture=lm.directional_texture;
            for(int k=0;k<3;++k){chart.color_scale[k]=lm.color_scale[k];chart.direction_scale[k]=lm.directional_scale[k];}
        }
        for(const auto& draw:scene.draws)if(draw.lightmap>=0) {
            auto& chart=charts[size_t(draw.lightmap)];used[size_t(draw.lightmap)]=true;
            for(uint32_t j=0;j<draw.vertex_count;++j) {
                const auto& v=scene.vertices[size_t(draw.first_vertex)+j];
                float uv[2]={half_to_float(float_to_half(v.u2)),half_to_float(float_to_half(v.v2))};
                for(int k=0;k<2;++k){chart.min_uv[k]=std::min(chart.min_uv[k],uv[k]);chart.max_uv[k]=std::max(chart.max_uv[k],uv[k]);}
            }
        }
        std::vector<IrradianceChart> active;std::vector<size_t> indices;
        for(size_t i=0;i<charts.size();++i)if(used[i]){active.push_back(charts[i]);indices.push_back(i);}
        IrradianceBake baked;std::string why;
        if(!bake_irradiance(active,opt.textures,opt.scene_name,opt.irradiance_samples,&baked,&why,opt.irradiance_divisor,opt.lightmap_format=="rgb9e5_mip")) {
            std::fprintf(stderr,"irradiance bake: %s\n",why.c_str());return 1;
        }
        std::filesystem::create_directories(opt.irradiance_textures);
        for(const auto& tex:baked.pages)
            if(!write_vita_texture(tex,opt.irradiance_textures+"/"+tex.name+".vtex",&why)) {
                std::fprintf(stderr,"irradiance write: %s\n",why.c_str());return 1;
            }
        for(size_t j=0;j<indices.size();++j) {
            auto& lm=scene.lightmaps[indices[j]];const auto& placement=baked.placements[j];
            lm.texture=baked.pages[size_t(placement.page)].name;lm.directional_texture.clear();
            lm.directional=false;lm.irradiance=true;
            for(int k=0;k<3;++k)lm.color_scale[k]=lm.directional_scale[k]=1;
            for(int k=0;k<2;++k){lm.uv_scale[k]=placement.scale[k];lm.uv_bias[k]=placement.bias[k];}
        }
        // Unused records have no draws; do not retain coefficient atlases in
        // the referenced texture table merely for unused metadata.
        for(size_t i=0;i<used.size();++i)if(!used[i]&&!indices.empty())scene.lightmaps[i]=scene.lightmaps[indices[0]];
        for(const auto& material:scene.materials)if(!material.texture.empty()) {
            const auto source=texture_path(opt,material.texture);
            const auto dest=opt.irradiance_textures+"/"+material.texture+".vtex";
            if(std::filesystem::absolute(source)!=std::filesystem::absolute(dest))
                std::filesystem::copy_file(source,dest,std::filesystem::copy_options::overwrite_existing);
        }
        std::printf("irradiance: %zu charts, %zu pages, factor %d, source %zu B, baked %zu B, peak %.6f; shared source footprint %zu texels (%zu differing scales), private gutters\n",
            active.size(),baked.pages.size(),opt.irradiance_samples,baked.source_bytes,baked.output_bytes,baked.peak,baked.shared_source_texels,baked.different_scale_shared_texels);
        std::printf("irradiance factors: 1x %zu, 2x %zu, 4x %zu charts\n",baked.factor_charts[0],baked.factor_charts[1],baked.factor_charts[2]);
        opt.textures=opt.irradiance_textures;scene.irradiance=true;
        // Character probe grid: the same baked irradiance scattered onto a
        // coarse world-space grid at every lit vertex, so the children can be
        // lit without a lightmap UV. Written beside the atlas for the device.
        const float probe_min[3]={scene.bmin.x,scene.bmin.y,scene.bmin.z};
        const float probe_max[3]={scene.bmax.x,scene.bmax.y,scene.bmax.z};
        baked_probes.reset(opt.limit_probes ? opt.probe_min : probe_min,
                           opt.limit_probes ? opt.probe_max : probe_max, 96.0f);
        {
            std::vector<int> placement_of(scene.lightmaps.size(), -1);
            for(size_t j=0;j<indices.size();++j) placement_of[indices[j]]=int(j);
            for(const SceneDraw& draw:scene.draws) {
                if(draw.lightmap<0 || size_t(draw.lightmap)>=placement_of.size())continue;
                const int pj=placement_of[size_t(draw.lightmap)];
                if(pj<0)continue;
                const IrradiancePlacement& placement=baked.placements[size_t(pj)];
                const TextureMip& page=baked.pages[size_t(placement.page)].mips[0];
                for(uint32_t v=0;v<draw.vertex_count;++v) {
                    const RenderVertex& rv=scene.vertices[size_t(draw.first_vertex)+v];
                    const float p[3]={rv.pos.x,rv.pos.y,rv.pos.z};
                    if (opt.limit_probes) {
                        bool inside = true;
                        for (int k = 0; k < 3; ++k)
                            inside &= p[k] >= opt.probe_min[k] && p[k] <= opt.probe_max[k];
                        if (!inside) continue;
                    }
                    const float u=rv.u2*placement.scale[0]+placement.bias[0];
                    const float w=rv.v2*placement.scale[1]+placement.bias[1];
                    const int x=std::min(page.width-1,std::max(0,int(u*float(page.width))));
                    const int y=std::min(page.height-1,std::max(0,int(w*float(page.height))));
                    const uint8_t* texel=page.data.data()+(size_t(y)*size_t(page.width)+size_t(x))*4;
                    const uint32_t packed=uint32_t(texel[0])|(uint32_t(texel[1])<<8)|
                                          (uint32_t(texel[2])<<16)|(uint32_t(texel[3])<<24);
                    float rgb[3]={0,0,0};
                    decode_rgb9e5(packed,rgb);
                    baked_probes.add(p,rgb);
                }
            }
            baked_probes.finalize();
            const std::string probe_path=opt.irradiance_textures+"/irradiance.probes";
            if(baked_probes.empty() || !baked_probes.samples) {
                std::printf("probes: no lit vertex scattered; character light disabled\n");
                baked_probes=vita::LightProbeGrid{};
            } else if(!baked_probes.save(probe_path,&why)) {
                std::fprintf(stderr,"probes: %s\n",why.c_str());return 1;
            } else {
                std::printf("probes: %s, %zu samples, %zu occupied cells, cell %.1f uu, %zu B\n",
                            probe_path.c_str(),size_t(baked_probes.samples),baked_probes.occupied(),
                            double(baked_probes.cell),baked_probes.bytes());
            }
        }
    }
    if (!write_scene_file(&scene, scene_path, &err)) {
        std::fprintf(stderr, "scene: %s\n", err.c_str());
        return 1;
    }
    if (!opt.source_map.empty()) {
        std::ofstream f(opt.source_map);
        f << "first_index,count,level\n";
        for (size_t i=0;i<scene.levels.size();) {
            size_t end=i+1; while(end<scene.levels.size() && scene.levels[end]==scene.levels[i]) ++end;
            f << i*3 << "," << (end-i)*3 << "," << scene.levels[i] << "\n"; i=end;
        }
        if(!f) return 1;
    }
    if (census) {
        std::fclose(census);
        std::printf("census: %d section rows -> %s\n", census_rows, opt.census.c_str());
    }
    int cull_volumes = 0;
    for (Object* o : lk.objects())
        if (o && o->package && level_set.count(o->package->name()) &&
            class_named(o, "CullDistanceVolume"))
            ++cull_volumes;
    std::printf("cull distance volumes in the level set: %d\n", cull_volumes);

    std::printf("\nscene: %zu vertices, %zu indices, %zu triangles, %zu draws, %zu materials, "
                "%zu lightmaps, %zu textures, %zu bytes\n",
                scene.vertices.size(), scene.indices.size(), scene.indices.size() / 3,
                scene.draws.size(), scene.materials.size(), scene.lightmaps.size(),
                scene.textures.size(), scene.bytes);
    std::printf("instances: %d placed, %d missing mesh; meshes %d loaded, %d failed; "
                "sections %d (%d drawn, %d no material)\n",
                stats.instances, stats.instances_missing, stats.meshes_loaded,
                stats.meshes_failed, stats.sections, stats.sections_drawn,
                stats.sections_no_material);
    std::printf("bsp: %d models, %d nodes, %d surfaces, %d triangles, %d node draws; "
                "model components %d (%d elements)\n",
                stats.bsp_models, stats.bsp_nodes, stats.bsp_surfaces, stats.bsp_triangles,
                stats.bsp_draws, stats.model_components, model_component_elements);
    std::printf("material use: %d/%d mesh sections (%.1f%%), %d/%d BSP node draws (%.1f%%), "
                "%d/%d BSP triangles (%.1f%%)\n",
                stats.sections_resolved, stats.sections,
                stats.sections ? 100.0 * stats.sections_resolved / stats.sections : 0.0,
                stats.bsp_node_draws_resolved, stats.bsp_node_draws,
                stats.bsp_node_draws ? 100.0 * stats.bsp_node_draws_resolved /
                                           stats.bsp_node_draws
                                     : 0.0,
                stats.bsp_triangles_resolved, stats.bsp_triangles,
                stats.bsp_triangles ? 100.0 * stats.bsp_triangles_resolved /
                                          stats.bsp_triangles
                                    : 0.0);
    if (opt.terrain)
        std::printf("terrain: %d actors, %d/%d components drawn, %u quads, %u tris, %u vertices, "
                    "%u authored hole cells kept, %u flipped diagonals, max seam gap %.3g uu, "
                    "%d layer diffuses, albedo %zu B, lightmap charts %zu texels\n",
                    terrain_totals.actors, terrain_totals.components_drawn, terrain_totals.components,
                    terrain_totals.quads, terrain_totals.tris, terrain_totals.vertices,
                    terrain_totals.hole_cells, terrain_totals.flipped, double(terrain_totals.seam_delta),
                    terrain_totals.layers, terrain_totals.albedo_bytes, terrain_totals.lightmap_texels);
    std::printf("materials recovered from the cooked material resource: %zu\n", recovered_materials.size());
    std::printf("materials: %d/%d unique resolved (%.1f%%); %d missing texture files\n",
                stats.materials_resolved, stats.materials_unique,
                stats.materials_unique ? 100.0 * stats.materials_resolved / stats.materials_unique
                                       : 0.0,
                stats.texture_files_missing);
    size_t lightmapped_draws = 0;
    for (const SceneDraw& d : scene.draws)
        if (d.lightmap >= 0) ++lightmapped_draws;
    std::printf("lightmaps: %zu table entries, %d/%d components bound, %zu/%zu draws lit; "
                "%d unlit components\n",
                scene.lightmaps.size(), stats.lightmapped_components,
                stats.lightmapped_components + stats.lightmap_components_missing,
                lightmapped_draws, scene.draws.size(), stats.lightmap_components_missing);
    if (!stats.unlit_draws.empty()) {
        // These bind the neutral white irradiance instead of a chart: their
        // brightness is not the cooked light, and a run.cfg arm cannot change
        // it. The BSP path has no per-surface lightmap rectangle yet.
        int unlit_tris = 0;
        for (const auto& kv : stats.unlit_draws) unlit_tris += kv.second;
        std::printf("unlit draws: %zu sources, %d triangles bind the white irradiance\n",
                    stats.unlit_draws.size(), unlit_tris);
        for (const auto& kv : stats.unlit_draws)
            std::printf("  unlit %-44s %6d tris\n", kv.first.c_str(), kv.second);
    }
    for (const auto& kv : material_cache) {
        const MaterialInfo& info = kv.second;
        if (info.unresolved)
            std::printf("  unresolved material %-42s %s\n", info.name.c_str(),
                        info.rule.c_str());
        else if (!info.texture_name.empty() && texture_path(opt, info.texture_name).empty())
            std::printf("  missing texture     %-42s -> %s\n", info.name.c_str(),
                        info.texture_name.c_str());
    }
    if (!stats.failures.empty()) {
        std::printf("failures:\n");
        for (const auto& kv : stats.failures)
            std::printf("  %6d  %s\n", kv.second, kv.first.c_str());
    }
    for (const std::string& n : stats.notes) std::printf("note: %s\n", n.c_str());
    std::printf("wrote %s\n", scene_path.c_str());

    std::vector<vita::SceneLightScale> vertex_scales;
    if(opt.render) {
        if (opt.grade_before)
            std::printf("scene grade: off (--grade-before control)\n");
        else if (!opt.lighting_before)
            std::printf("scene grade: Chapter1_L1_Minge_World.PostProcessVolume_1 "
                        "desat 0.35 mid 1.25 1.25 1.15 high 0.50 0.50 1.00\n");
    }
    if(opt.render && !opt.lighting_before && !opt.lighting_reference) {
        vita::SceneData input,batched;
        std::string why;
        if(!vita::load_scene_file(opt.scene+"/"+opt.scene_name+".vsc",&input,&why) ||
           !(scene.irradiance ? vita::batch_irradiance_scene(input,&batched,&why) :
                                 vita::batch_lit_scene(input,&batched,&vertex_scales,&why))) {
            std::fprintf(stderr,"preview batching: %s\n",why.c_str());return 1;
        }
        scene.vertices.clear();scene.draws.clear();scene.indices.assign(batched.indices.begin(),batched.indices.end());
        for(const auto& v:batched.vertices) {
            RenderVertex out;out.pos={v.x,v.y,v.z};out.u=half_to_float(v.u);out.v=half_to_float(v.v);
            if(scene.irradiance)vita::irradiance_vertex_uv(v,&out.u2,&out.v2);
            else {out.u2=half_to_float(v.u2);out.v2=half_to_float(v.v2);}
            out.normal={v.nx/127.5f-1,v.ny/127.5f-1,v.nz/127.5f-1};
            scene.vertices.push_back(out);
        }
        for(const auto& d:batched.draws) {
            SceneDraw out;out.first_index=d.first_index;out.index_count=d.index_count;
            out.first_vertex=d.first_vertex;out.vertex_count=d.vertex_count;
            out.material=d.material_index;out.lightmap=d.lightmap_index;
            out.binding=d.binding_index;out.source=d.flags;scene.draws.push_back(out);
        }
        std::printf("runtime batching: %zu -> %zu draws, %zu scale bytes\n",input.draws.size(),batched.draws.size(),vertex_scales.size()*sizeof(vita::SceneLightScale));
    }
    // The level's skeletal actors (amr_npc --convert): appended after the .vsc
    // is written and after the level batching, since the Vita draws them from
    // their own dynamic streams (the batching above rebuilds the level only).
    if (!opt.npc_dir.empty())
        append_npc_scene(&scene, opt.npc_dir, opt.npc_time,
                         baked_probes.empty() ? nullptr : &baked_probes, opt.character_unlit);
    if (opt.obj) {
        int textures_written = 0;
        std::string oerr;
        if (export_obj(scene, opt.preview, opt.textures, &textures_written, &oerr))
            std::printf("obj: %s/scene.obj, scene.mtl, %d texture PNGs\n", opt.preview.c_str(),
                        textures_written);
        else
            std::printf("obj failed: %s\n", oerr.c_str());
    }

    if (opt.render) {
        std::vector<Image> camera_images(scene.textures.size());
        int camera_loaded = 0;
        for (size_t t = 0; t < scene.textures.size(); ++t)
            if (load_image_dirs(opt.preview_textures.empty()?opt.textures:opt.preview_textures, opt.npc_dir, scene.textures[t], &camera_images[t], opt.preview_lightmap_encoding))
                ++camera_loaded;
        if (opt.camera) {
            const float yaw = opt.cam_yaw * 3.14159265358979f / 180.0f;
            const float pitch = opt.cam_pitch * 3.14159265358979f / 180.0f;
            const float cp = std::cos(pitch), sp = std::sin(pitch);
            const float cy = std::cos(yaw), sy = std::sin(yaw);
            Camera cam;
            cam.eye = v3(opt.cam_eye[0], opt.cam_eye[1], opt.cam_eye[2]);
            cam.fwd = v3(cy * cp, sy * cp, sp);
            cam.right = v3(-sy, cy, 0);
            cam.up = v3(cam.fwd.y * cam.right.z - cam.fwd.z * cam.right.y,
                        cam.fwd.z * cam.right.x - cam.fwd.x * cam.right.z,
                        cam.fwd.x * cam.right.y - cam.fwd.y * cam.right.x);
            cam.width = opt.width;
            cam.height = opt.height;
            cam.focal = float(opt.width) * 0.5f /
                        std::tan(opt.cam_hfov * 3.14159265358979f / 360.0f);
            std::printf("camera textures: %d/%zu loaded\n", camera_loaded, scene.textures.size());
            std::filesystem::create_directories(opt.preview, ec);
            render_view(scene, camera_images, cam, opt.preview + "/" + opt.cam_name + ".png", false, opt.lighting_before, vertex_scales.empty()?nullptr:&vertex_scales, opt.lighting_reference||opt.lighting_reference_batch, opt.grade_before, opt.grade_mode, opt.display_gamma,
                        vita::post_volume_for_scene(scene_path));
            std::printf("view %s/%s.png\n", opt.preview.c_str(), opt.cam_name.c_str());
        }
        Object* player_start = nullptr;
        for (Object* o : lk.objects()) {
            if (!o || !o->package || !level_set.count(o->package->name())) continue;
            if (class_named(o, "PlayerStart")) {
                if (!player_start || names().str(o->name) == "PlayerStart_0") player_start = o;
            }
        }
        if (player_start) {
            const Vec3 loc = prop_vec(player_start, "Location", v3(0, 0, 0));
            const Rot3 rot = prop_rot(player_start, "Rotation");
            std::printf("PlayerStart %s at (%.2f %.2f %.2f) rot (%d %d %d)\n",
                        names().str(player_start->name).c_str(), double(loc.x), double(loc.y),
                        double(loc.z), rot.pitch, rot.yaw, rot.roll);
            std::vector<Image> images(scene.textures.size());
            int loaded_images = 0;
            for (size_t t = 0; t < scene.textures.size(); ++t)
                if (load_image_dirs(opt.textures, opt.npc_dir, scene.textures[t], &images[t]))
                    ++loaded_images;
            std::printf("render textures: %d/%zu loaded\n", loaded_images, scene.textures.size());
            std::filesystem::create_directories(opt.preview, ec);
            float x[3], y[3], z[3];
            auto make_view = [&](int yaw, const std::string& name) {
                collision_rot_axes(rot.pitch, yaw, rot.roll, x, y, z);
                Camera cam;
                cam.eye = add(loc, mul(v3(z[0], z[1], z[2]), 32.0f));
                cam.fwd = v3(x[0], x[1], x[2]);
                cam.right = v3(y[0], y[1], y[2]);
                cam.up = v3(z[0], z[1], z[2]);
                cam.width = opt.width;
                cam.height = opt.height;
                cam.focal = float(opt.width) * 0.5f;
                render_view(scene, images, cam, opt.preview + "/" + name + ".png", false, opt.lighting_before, vertex_scales.empty()?nullptr:&vertex_scales, opt.lighting_reference||opt.lighting_reference_batch, opt.grade_before, opt.grade_mode, opt.display_gamma,
                        vita::post_volume_for_scene(scene_path));
                std::printf("view %s\n", (opt.preview + "/" + name + ".png").c_str());
            };
            if (opt.views >= 1) make_view(rot.yaw, "playerstart_0");
            if (opt.views >= 2) make_view(rot.yaw + 32768, "playerstart_0_back");
            if (opt.views >= 3) make_view(rot.yaw - 16384, "playerstart_0_corridor");
            auto make_center_view = [&](int yaw, const std::string& name) {
                collision_rot_axes(0, yaw, 0, x, y, z);
                Camera cam;
                cam.eye = v3((scene.bmin.x + scene.bmax.x) * 0.5f,
                             (scene.bmin.y + scene.bmax.y) * 0.5f, loc.z);
                cam.fwd = v3(x[0], x[1], x[2]);
                cam.right = v3(y[0], y[1], y[2]);
                cam.up = v3(z[0], z[1], z[2]);
                cam.width = opt.width;
                cam.height = opt.height;
                cam.focal = float(opt.width) * 0.5f;
                render_view(scene, images, cam, opt.preview + "/" + name + ".png", false, opt.lighting_before, vertex_scales.empty()?nullptr:&vertex_scales, opt.lighting_reference||opt.lighting_reference_batch, opt.grade_before, opt.grade_mode, opt.display_gamma,
                        vita::post_volume_for_scene(scene_path));
                std::printf("view %s/%s.png\n", opt.preview.c_str(), name.c_str());
            };
            if (opt.views >= 5) make_center_view(32768, "hallway_center");
            if (opt.views >= 6) make_center_view(0, "hallway_center_back");
            if (opt.views >= 4) {
                Camera cam;
                cam.eye = v3((scene.bmin.x + scene.bmax.x) * 0.5f,
                             (scene.bmin.y + scene.bmax.y) * 0.5f,
                             scene.bmax.z + 2400.0f);
                cam.fwd = v3(0, 0, -1);
                cam.right = v3(0, 1, 0);
                cam.up = v3(1, 0, 0);
                cam.width = opt.width;
                cam.height = opt.height;
                cam.focal = float(opt.width) * 0.75f;
                render_view(scene, images, cam, opt.preview + "/overhead.png", true, opt.lighting_before, vertex_scales.empty()?nullptr:&vertex_scales, opt.lighting_reference||opt.lighting_reference_batch, opt.grade_before, opt.grade_mode, opt.display_gamma,
                        vita::post_volume_for_scene(scene_path));
                std::printf("view %s/overhead.png\n", opt.preview.c_str());
            }
        } else {
            std::printf("no PlayerStart found, no views\n");
        }
    }
    return stats.meshes_failed ? 3 : 0;
}
