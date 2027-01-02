// Host-only campaign cook. Legacy Edge staging also supports the live Pt2 handoff.
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "chapter_argument.h"
#include "core/animtree.h"
#include "core/audio_data.h"
#include "core/audio_runtime.h"
#include "core/body_blob.h"
#include "core/body_blob_cook.h"
#include "core/cache_hash.h"
#include "core/collision.h"
#include "core/material.h"
#include "core/me_campaign.h"
#include "core/me_placement.h"
#include "core/me_post.h"
#include "core/me_sp01.h"
#include "core/props.h"
#include "core/world.h"
#include "me_ad_material.h"
#include "me_beam_material.h"
#include "me_waves_material.h"
#include "me_water_sheet.h"
#include "me_decal_cook.h"
#include "me_surface_effect.h"
#include "me_diffuse_material.h"
#include "me_material_states.h"
#include "me_mirror_material.h"
#include "me_mirror_cook.h"
#include "me_screens.h"
#include "me_worn_materials.h"
#include "me_lightmaps.h"
#include "core/me_mesh_bodies.h"
#include "me_spread_layer.h"
#include "core/me_level_factories.h"
#include "me_mover_light.h"
#include "me_scene_writer.h"
#include "me_sky.h"
#include "me_strip_door.h"
#include "me_wire_mesh.h"
#include "vita/draw_reach.h"
#include "vita/me_scene_material.h"
#include "vita/scene_batch.h"

#define STB_VORBIS_HEADER_ONLY
#include "../third_party/stb_vorbis.c"

#ifdef __APPLE__
extern char** environ;  // macOS declares it in no header
#endif

namespace fs = std::filesystem;
namespace amr::me::story_cook {

// Survey mode: write each problem as "zone level kind object reason" and go on.
// The files of such a cook are not complete and are never installed.
struct Survey {
    std::ofstream file;
    std::string zone;

    explicit operator bool() const { return file.is_open(); }
    void add(const std::string& level, const char* kind, const std::string& object, std::string why) {
        std::replace(why.begin(), why.end(), '\n', ' ');
        std::replace(why.begin(), why.end(), '\t', ' ');
        file << zone << '\t' << level << '\t' << kind << '\t' << object << '\t' << why << std::endl;
    }
    // Run one part of the cook. Outside a survey an error stops the cook.
    template<class Step>
    bool run(const std::string& level, const char* kind, const std::string& object, const Step& step) {
        if (!*this) { step(); return true; }
        try { step(); return true; }
        catch (const std::exception& e) { add(level, kind, object, e.what()); }
        return false;
    }
};
Survey survey;

// Intern the final VTX1 file, including its header, addressing and mip layout.
// Leave all local slot numbers (including Beast page indices) intact.
std::string intern_texture(const fs::path& scene, const std::string& name, const fs::path& catalog) {
    const auto src = scene / name;
    Sha256Digest digest;
    uint64_t bytes;
    if (!sha256_file(src.string(), &bytes, &digest) || !bytes)
        throw std::runtime_error("cannot hash " + src.string());
    fs::create_directories(catalog);
    const auto dst = catalog / (sha256_hex(digest) + ".vtex");
    if (fs::exists(dst)) {
        std::ifstream a(src, std::ios::binary), b(dst, std::ios::binary);
        using It = std::istreambuf_iterator<char>;
        if (!a || !b || fs::file_size(dst) != bytes || !std::equal(It(a), It(), It(b), It()))
            throw std::runtime_error("inconsistent texture catalog: " + dst.string());
        a.close();
        fs::remove(src);
    } else {
        fs::rename(src, dst);
    }
    return dst.filename().string();
}

void intern_textures(const fs::path& scene, std::vector<std::string>& slots, const fs::path& catalog) {
    // Multiple slots (e.g. dome materials) can refer to one source file.
    // Move it once, retaining slot indices for both materials and lightmaps.
    std::map<std::string, std::string> files;
    for (auto& name : slots) {
        auto [it, fresh] = files.try_emplace(name);
        if (fresh) it->second = intern_texture(scene, name, catalog);
        name = it->second;
    }
}

template<class T>
T value(const Object* obj, const char* field, PropKind kind) {
    T result{};
    if (!obj || !obj->props || !obj->cls) return result;
    const auto* p = obj->cls->find_prop(names().make(field));
    if (p && p->pk == kind && p->elem_size >= int(sizeof(T)))
        std::memcpy(&result, obj->props + p->offset, sizeof result);
    return result;
}

bool flag(const Object* obj, const char* field) {
    const auto* p = obj && obj->cls && obj->props ? obj->cls->find_prop(names().make(field)) : nullptr;
    return p && p->pk == PropKind::Bool && bool_get(p, obj->props + p->offset);
}

struct Transform {
    float m[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    bool mirrored = false;

    Transform() = default;  // stays in place
    explicit Transform(Object* component) {
        float parent[3];
        collision_component_parent_transform(component->outer, component, m, parent);
        for (int k = 0; k < 3; ++k)
            for (int j = 0; j < 3; ++j) m[4*k+j] *= parent[k];
        Vec3 scale;
        collision_compose_collection_transform(component, m, &scale);
        for (int j = 0; j < 3; ++j) {
            m[j] *= scale.x;
            m[4+j] *= scale.y;
            m[8+j] *= scale.z;
        }
        mirrored = m[0] * (m[5]*m[10] - m[6]*m[9]) - m[1] * (m[4]*m[10] - m[6]*m[8]) +
                   m[2] * (m[4]*m[9] - m[5]*m[8]) < 0;
    }
    Vec3 point(const Vec3& p) const {
        auto axis = [&](int i) { return p.x*m[i] + p.y*m[i+4] + p.z*m[i+8] + m[i+12]; };
        return {axis(0), axis(1), axis(2)};
    }
    Vec3 direction(const Vec3& d) const {
        auto axis = [&](int i) { return d.x*m[i] + d.y*m[i+4] + d.z*m[i+8]; };
        const Vec3 out{axis(0), axis(1), axis(2)};
        const float length = std::max(std::sqrt(out.x*out.x + out.y*out.y + out.z*out.z), 1e-20f);
        return {out.x/length, out.y/length, out.z/length};
    }
    // A normal follows the cofactors, so an uneven scale keeps it square to the surface.
    Vec3 normal(const Vec3& n) const {
        float out[3], length = 0;
        for (int k = 0; k < 3; ++k) {
            const int a = (k+1)%3, b = (k+2)%3;
            out[k] = n.x*(m[4+a]*m[8+b]-m[4+b]*m[8+a]) + n.y*(m[8+a]*m[b]-m[8+b]*m[a]) +
                     n.z*(m[a]*m[4+b]-m[b]*m[4+a]);
            length += out[k]*out[k];
        }
        length = (mirrored ? -1 : 1) * std::max(std::sqrt(length), 1e-20f);
        return {out[0]/length, out[1]/length, out[2]/length};
    }
};

// Opaque BC1 range fit for the almost neutral rooftop. Keep a complete
// filtered chain without paying for an uncompressed 8x8 repeat on device.
void roof_block(const uint8_t rgb[16][3], uint8_t* dst) {
    int lo = 0, hi = 0;
    auto luma = [&](int i) { return rgb[i][0] + 2 * rgb[i][1] + rgb[i][2]; };
    for (int i = 1; i < 16; ++i) {
        if (luma(i) < luma(lo)) lo = i;
        if (luma(i) > luma(hi)) hi = i;
    }
    auto pack = [&](int i) {
        auto q = [&](int c, int top) { return (rgb[i][c] * top + 127) / 255; };
        return uint16_t(q(0, 31) << 11 | q(1, 63) << 5 | q(2, 31));
    };
    auto a = pack(hi), b = pack(lo);
    if (a < b) { std::swap(a, b); std::swap(lo, hi); }
    uint32_t indices = 0;
    if (a != b) {
        const int span = luma(hi) - luma(lo);
        const int selectors[] = {1, 3, 2, 0};
        for (int i = 0; i < 16; ++i) {
            const int t = (3 * (luma(i) - luma(lo)) + span / 2) / span;
            indices |= uint32_t(selectors[t]) << (2 * i);
        }
    }
    std::memcpy(dst, &a, 2);
    std::memcpy(dst + 2, &b, 2);
    std::memcpy(dst + 4, &indices, 4);
}

TextureData bake_roof(const TextureData& base, const TextureData& dirt, const TextureData& mask) {
    TextureData result;
    result.name = "RoofLayers";
    result.format = TextureFormat::DXT1;
    result.srgb = true;
    result.width = result.height = 1024;
    float linear[256];
    for (int i = 0; i < 256; ++i) linear[i] = pc_srgb_sample(uint8_t(i));
    for (int side = result.width; side >= 4; side /= 2) {
        struct Plane {
            int width, repeats;
            std::vector<uint8_t> pixels;
            const uint8_t* at(int x, int y, int size) const {
                auto coord = [&](int i) { return ((2*i+1) * width * repeats / (2*size)) % width; };
                return pixels.data() + 4 * (coord(y)*width + coord(x));
            }
        };
        auto plane = [&](const TextureData& tex, int repeats) {
            const auto it = std::find_if(tex.mips.begin(), tex.mips.end(), [&](const auto& m) {
                return m.width <= std::max(4, side / repeats);
            });
            if (!tex.srgb || it == tex.mips.end() || it->width != it->height)
                throw std::runtime_error("invalid roof layer " + tex.name);
            Plane p{it->width, repeats, {}};
            std::string why;
            if (!decode_texture_mip(*it, tex.format, &p.pixels, &why)) throw std::runtime_error(why);
            return p;
        };
        const auto d = plane(base, 8), sand = plane(dirt, 16), coverage = plane(mask, 1);
        auto& mip = result.mips.emplace_back();
        mip.width = mip.height = side;
        mip.data.resize(side * side / 2);
        for (int y = 0; y < side; y += 4) for (int x = 0; x < side; x += 4) {
            uint8_t rgb[16][3];
            for (int i = 0; i < 16; ++i) {
                const int u = x + i % 4, v = y + i / 4;
                const auto* a = d.at(u, v, side);
                const auto* b = sand.at(u, v, side);
                const float mix = (b[3] / 255.f) * (1 - linear[coverage.at(u, v, side)[1]]);
                for (int c = 0; c < 3; ++c) {
                    const float value = linear[a[c]] + mix * (linear[b[c]] - linear[a[c]]);
                    rgb[i][c] = uint8_t(std::lround(255 * vita::xbox_linear_to_gamma(value)));
                }
            }
            roof_block(rgb, mip.data.data() + (y / 4 * (side / 4) + x / 4) * 8);
        }
    }
    return result;
}

// Preserve the BC colour block and supply explicit 4-bit alpha (GXM UBC2).
// Map the authored threshold onto the existing fragment shader's 0.5 test.
// Direct DXT3/5 diffuse alpha never passes through this conversion.
void pack_cutout(TextureData& color, const TextureData& mask, int channel, float clip) {
    if (mask.mips.empty() || !(clip > 0 && clip < 1) || channel < 0 || channel > 3 ||
        (color.format != TextureFormat::DXT1 && color.format != TextureFormat::DXT3 &&
         color.format != TextureFormat::DXT5))
        throw std::runtime_error("unsupported cutout: " + color.name);
    uint8_t alpha[256];
    for (int i = 0; i < 256; ++i) {
        const float a = mask.srgb && channel != 3 ? pc_srgb_sample(uint8_t(i)) : i / 255.f;
        alpha[i] = uint8_t(std::lround(graph::cutout_alpha(a, clip) * 15));
    }
    const int stride = color.format == TextureFormat::DXT1 ? 8 : 16;
    for (size_t level = 0; level < color.mips.size(); ++level) {
        auto& m = color.mips[level];
        const auto& src = mask.mips[std::min(level, mask.mips.size() - 1)];
        std::vector<uint8_t> rgba;
        std::string why;
        if (!decode_texture_mip(src, mask.format, &rgba, &why)) throw std::runtime_error(why);
        const int bw = (m.width + 3) / 4, bh = (m.height + 3) / 4;
        if (m.data.size() != size_t(bw * bh * stride)) throw std::runtime_error("bad BC extent");
        std::vector<uint8_t> data(size_t(bw * bh) * 16);
        for (int block = 0; block < bw * bh; ++block) {
            auto* dst = data.data() + block * 16;
            std::memcpy(dst + 8, m.data.data() + block * stride + stride - 8, 8);
            for (int i = 0; i < 16; ++i) {
                const int x = std::min(m.width - 1, block % bw * 4 + i % 4);
                const int y = std::min(m.height - 1, block / bw * 4 + i / 4);
                const int u = x * src.width / m.width, v = y * src.height / m.height;
                dst[i / 2] |= alpha[rgba[(v * src.width + u) * 4 + channel]] << (4 * (i % 2));
            }
        }
        m.data.swap(data);
    }
    color.format = TextureFormat::DXT3;
}

struct MoverLights : Casters {
    std::vector<PlacedLight> lights;
    std::ostringstream placed_lights;
};

struct ChapterLights {
    ScalarWrites scalar_writes;
    std::map<std::string, MoverLights> maps;
    std::map<std::string, std::set<std::string>> neighbours;
};

// The vertex-light shader interpolates an already encoded value. Use
// the two UV pairs of the lit shader instead. The hardware filters (R,G,1)
// here and (1,1,B) in the light atlas, both in linear space.
inline TextureData red_green_ramp() {
    TextureData t;
    t.name = "VertexRG";
    t.format = TextureFormat::RGBA16F;
    auto& m = t.mips.emplace_back();
    m.width = t.width = 8;  // linear GXM row alignment
    m.height = t.height = 2;
    for (int y = 0; y < m.height; ++y) for (int x = 0; x < m.width; ++x) {
        const uint16_t rgba[] = {float_to_half(x ? 1.f : 0.f),float_to_half(float(y)),
                                 float_to_half(1.f),float_to_half(1.f)};
        const auto* bytes = reinterpret_cast<const uint8_t*>(rgba);
        m.data.insert(m.data.end(),bytes,bytes+sizeof rgba);
    }
    return t;
}

inline void vertex_colour_uv(vita::SceneVertex& v, uint32_t packed) {
    const auto channel = [&](int shift) { return float((packed >> shift) & 255) / 255; };
    v.u = vita::positive_half((channel(16)+.5f)/8);
    v.v = vita::positive_half((channel(8)+.5f)/2);
    v.u2 = vita::positive_half(channel(0));
    v.v2 = 0;
}

struct Cook {
    Linker& lk;
    fs::path assets, dst;
    LightPages pages;
    TextureCacheSet owners;
    std::unique_ptr<Package> fx_view;
    vita::SceneData scene;
    std::ofstream levels, views, manifest;
    std::map<Object*, RenderMesh> meshes;
    std::map<Object*, MaterialInfo> materials;
    std::set<Object*> ads;
    std::vector<std::string> rules;
    std::ofstream mutable_draws;
    fs::path catalog;
    bool campaign = false;
    std::vector<float> emission;
    std::map<Object*, bool> emitters;
    std::set<int> glowing_slots;
    std::map<Object*, graph::Program> programs, still_programs;
    inline static bool water_layers = false;
    inline static bool beams_behind = true;  // --no-beams-behind: a beam ends on the first wall
    Object* sky = nullptr;  // the cube that stands for the outdoors on this map
    inline static bool highlights = true;  // --no-highlights: the images without SpecularColor, for a comparison
    std::optional<SettableScalars> settable;
    std::optional<SettableColours> colours;
    ScalarTracks scalar_tracks;
    std::optional<WornMaterials> worn;
    vita::WornMaterial wearing;  // the surface that is cooked now, when Kismet changes its material
    int worn_draws = 0, tinted = 0;
    float least_emission = 0;  // what the other looks of the surface need
    float surface_light = .5f;  // the light that the image is exact at
    static inline ScreenFrames screens;  // --screens
    static inline fs::path screens_out;  // the films of the console
    static inline bool screen_times = true;  // --no-screen-times: a screen keeps its first picture
    bool filming = false;                // the pictures of a film are baked: full size, and one emission
    std::map<Object*, TextureData> film_layers;
    std::string film_file;               // of the material that `lower` made last
    std::function<float()> moving_light;  // the light of the moving section that is cooked now
    int looks = 0;
    std::map<Object*, std::optional<beam::Match>> beams;  // what the additive materials are
    std::map<std::tuple<Object*, bool, bool, Object*, unsigned, const RenderMesh*, unsigned, std::string>, int> slots;
    std::map<int, MaterialCoordinates> baked_uv;
    struct EmittingLayer { MaterialCoordinates uv; int texture; };
    std::map<int, EmittingLayer> emitting;
    std::map<size_t, std::array<uint16_t,2>> emission_uv;
    std::set<int> vertex_emission;
    std::map<int, int> light_pass;  // diffuse slot to the independent emissive draw
    std::map<int, Stain> stains;  // by material: what its light charts are multiplied by
    // --pattern-size, --patterns: keep a pattern that repeats apart from what is spread over the surface, for all surfaces
    // where it works or for those of a list, with the size of each. See docs/engine/rule-pattern-apart.md.
    inline static int pattern_size = 0;
    inline static bool streamed = false;  // intermediate scene for me_stream_pack
    inline static bool srgb_textures = false;
    inline static std::map<std::string,int> diffuse_caps;
    inline static bool planned = false;
    int diffuse_cap(const std::string& name) const {
        auto it = diffuse_caps.find(name);
        return it == diffuse_caps.end() ? max_diffuse : it->second;
    }
    inline static bool no_budget = false;  // a scene to compare with, for no console
    inline static std::map<std::string, int> chosen;
    std::map<int, std::string> pattern_keys;  // by material, of those that are apart
    static std::string pattern_key(Object* material, Object* mesh, unsigned first) {
        return material->path() + '|' + mesh->path() + '|' + std::to_string(first);
    }
    bool has_looks = false;  // the material that is cooked now: its looks share the vertices and the light chart, so it stays whole
    Object* drawn_mesh = nullptr;  // the asset of the component that is cooked now
    std::ofstream provenance;
    int beam_materials = 0, added_light = 0;
    int baked = 0, glowing = 0, coverage = 0, scalar_alpha = 0, diagnostics = 0;
    std::map<std::string, int> textures;
    std::map<Sha256Digest, int> texture_hashes;
    std::map<Sha256Digest, int> roof_layers;
    int texture_dedups = 0;
    std::set<Object*> planes;
    int max_diffuse;
    int max_backdrop;
    Object* start;
    std::string stem;
    int placed = 0, hidden = 0, absent = 0, overrides = 0, vertex_lit = 0, atlas_lit = 0;
    int models = 0, bsp_faces = 0, num_views = 0, override_lists = 0;
    int override_slots = 0, non_null_slots = 0, loi_actors = 0, loi_draws = 0;
    size_t own_channels = 0, unset_channels = 0;  // draws with other lighting channels than a wall, meshes without any
    // Moving meshes without a light map: lit in finish(), when every light and wall is known.
    struct Mover {
        LitActor actor;
        size_t first_vertex;
        std::vector<Vec3> normals;
        std::string level, path;
    };
    MoverLights local;
    const ChapterLights* chapter = nullptr;
    MoverLights* gathering = nullptr;
    std::vector<Mover> movers;
    std::set<size_t> moving_draws;
    std::vector<Vec3>* emitted_normals = nullptr;
    std::vector<size_t> beam_draws;
    std::map<size_t, std::string> beam_reach;  // the row of reach.tsv of a beam, without its draw
    // Cloth that only PhysX shows, and what stands there without PhysX. See me_strip_door.h.
    struct Hanging {
        Object *component, *material;
        const SkelMesh* mesh;
        Transform pose;
    };
    std::map<std::string, std::pair<std::vector<Hanging>, std::vector<strip::Cloth>>> cloths;  // by level
    std::map<Object*, SkelMesh> cloth_meshes;
    std::list<RenderMesh> door_meshes;  // a material slot may know its mesh by the address
    std::vector<std::pair<strip::Box, std::string>> replacements;
    int strip_doors = 0;
    // A placed panel of a wire mesh. See emit_wire_meshes().
    struct Panel {
        Object* component;
        Object* material;
        const RenderMesh* mesh;
        uint32_t first, count;
        int section;
        Transform pose;
        std::optional<MeLightMap> light;  // on its vertices
        strip::Box box;
    };
    std::map<std::string, std::vector<Panel>> panels;  // by level
    LevelDecals<Cook, Transform> decals{*this};  // me_decal_cook.h
    bool mirrors = false;  // the map behind the menu: its water shows a picture that the PC draws from below
    std::optional<std::map<Object*, me::Mirror>> level_mirrors;  // by the picture that each one draws
    std::function<bool(Object*)> reflects = [this](Object* t) {
        if (!level_mirrors) level_mirrors = me::mirrors::of_maps(lk, [](Object* component) { return Transform(component); });
        return level_mirrors->count(t) != 0;
    };
    std::optional<graph::Vec> sky_light;  // the mean light of its sky, which stands for that picture
    bool joining = false;  // the next draw becomes a part of the last one
    std::vector<std::string> draw_levels;  // the level of each draw
    // How far each placed mesh is drawn: vita/draw_reach.h. Only of those that have a distance and stand still.
    std::map<Object*, vita::DrawReach> reaches;
    std::ofstream reach_rows;

    static bool is_backdrop_texture(const std::string& package, const std::string& mat_name) {
        if (mat_name.compare(0, 16, "M_Advertisement.") == 0 ||
            mat_name.compare(0, 8, "M_Logos.") == 0 ||
            mat_name.compare(0, 6, "M_ads.") == 0 ||
            mat_name.compare(0, 13, "P_Commercial.") == 0)
            return false;
        if (mat_name.compare(0, 8, "B_Vista.") == 0 ||
            mat_name.compare(0, 5, "B_BD_") == 0)
            return true;
        return NameTable::lower(package).find("_bac") != std::string::npos;
    }

    // Gather lights and opaque walls without opening zone outputs or decoding textures.
    explicit Cook(Linker& linker)
        : lk(linker), pages(fs::path{}), owners("", TexturePlatform::GogPC), campaign(true),
          max_diffuse(0), max_backdrop(0), start(nullptr) {}

    Cook(Linker& linker, const fs::path& input, const fs::path& output,
         const fs::path& cooked, int limit, Object* checkpoint, std::string scene_stem,
         bool story = false, fs::path shared = {})
        : lk(linker), assets(input), dst(output), pages(input), owners(cooked.string(), TexturePlatform::GogPC),
          catalog(std::move(shared)), campaign(story),
          max_diffuse(limit), max_backdrop(std::min(limit, 256)), start(checkpoint), stem(std::move(scene_stem)) {
        if (water_layers) water::check_shaders((cooked / "RefShaderCache-PC-D3D-SM3.upk").string());
        fs::create_directories(assets);
        for (const auto& file : fs::recursive_directory_iterator(cooked))
            if (file.is_regular_file() && NameTable::lower(file.path().extension().string()) == ".upk")
                owners.add_pc_owner(file.path().stem().string(), file.path().string());
        scene.flags = vita::kScene16BitLocalIndices | vita::kSceneZUp |
                      vita::kSceneBakedWorldTransforms | vita::kSceneBakedIrradiance |
                      vita::kSceneDistinctMaterials;
        std::fill_n(scene.bounds_min, 3, INFINITY);
        std::fill_n(scene.bounds_max, 3, -INFINITY);
        for (auto* file : {&levels, &views, &manifest})
            file->exceptions(std::ios::failbit | std::ios::badbit);
        levels.open(dst / "source-map.csv");
        levels << "first_index,index_count,level\n";
        reach_rows.exceptions(std::ios::failbit | std::ios::badbit);
        reach_rows.open(dst / "reach.tsv");
        reach_rows << std::setprecision(9) << "draw\tx\ty\tz\tdistance\n";
        decals.drawn = [&](const std::vector<Object*>& surfaces) { reach(surfaces); };
        views.open(dst / (stem + ".vsc.views"));
        views << std::setprecision(9);
        provenance.exceptions(std::ios::failbit | std::ios::badbit);
        provenance.open(dst / "material-graph.tsv");
        decals.open(dst / "decals.tsv");
        provenance << "draw\tlevel\tpackage\texport\tslot\tuv\tu\tv\ttranslucent\tfresnel\treflection\trecipe_v1\n";
        manifest.open(dst / "materials.tsv");
        manifest << "material\tflags\ttexture\trule\n";
        if (campaign) {
            mutable_draws.exceptions(std::ios::failbit | std::ios::badbit);
            mutable_draws.open(dst / "components.tsv");
            mutable_draws << "draw\tlevel\tactor_export\tactor\tcomponent_export\tcomponent\tsection\tmaterial_package\tmaterial_export\tmaterial\thidden\n";
        }
    }

    TextureData source(Object* obj, int limit = -1) {
        if (!obj) throw std::runtime_error("missing texture source");
        if (screens.find(obj)) return screens.picture(obj, filming ? 0 : limit < 0 ? max_diffuse : limit);
        if (filming) {
            if (auto it = film_layers.find(obj); it != film_layers.end()) return it->second;
            filming = false;
            auto layer = source(obj, limit);
            filming = true;
            return film_layers.emplace(obj, std::move(layer)).first->second;
        }
        TextureData t;
        std::string error;
        if (campaign && obj->package && obj->package->name() == "FX_TextureGeneric") {
            // Only the NativeData differs. Keep the linked object, path,
            // class, tags and package digest from the retail provider.
            if (!fx_view) {
                Sha256Digest digest;
                uint64_t bytes;
                if (!sha256_file(obj->package->source_path(), &bytes, &digest))
                    throw std::runtime_error("cannot hash FX_TextureGeneric");
                const auto file = assets.parent_path() / "texture-views" / sha256_hex(digest) / "FX_TextureGeneric.upk";
                fx_view = Package::load_file(file.string(), Package::Mode::kWhole, &error);
                if (!fx_view) throw std::runtime_error("prepare texture view with me_sp01_graph.py --chapter: " + error);
            }
            Object view(*obj);
            view.package = fx_view.get();
            if (view.package->exports().at(view.export_index).name != obj->name ||
                !load_texture(&view, owners, limit < 0 ? max_diffuse : limit, &t, &error))
                throw std::runtime_error(obj->path() + ": invalid loose texture: " + error);
            std::cout << "provider " << obj->package->name() << '#' << obj->export_index + 1
                      << ' ' << obj->path() << '\n';
            return t;
        }
        if (!load_texture(obj, owners, limit < 0 ? max_diffuse : limit, &t, &error))
            throw std::runtime_error(obj->path() + ": " + error);
        return t;
    }

    static Sha256Digest texture_digest(const TextureData& t) {
        Sha256 hash;
        const uint8_t meta[2] = {uint8_t(t.format), t.storage_flags()};
        hash.update(meta, sizeof meta);
        for (const auto& m : t.mips) {
            const uint32_t wh[2] = {uint32_t(m.width), uint32_t(m.height)};
            hash.update(wh, sizeof wh);
            hash.update(m.data.data(), m.data.size());
        }
        return hash.digest();
    }

    int texture(const MaterialInfo& info, const std::string& mat_name, const AdMaterial& ad, bool hardware_srgb) {
        auto* obj = info.texture;
        if (!obj || !obj->package || obj->export_index < 0) return -1;
        // Different instances can share the same source logo and use
        // different colours. Deduplicate after evaluating the graph.
        auto name = ad.mask ? "Ad-" + asset_name(info.material) : asset_name(obj);
        const bool pack = info.opacity_texture &&
            (info.opacity_texture != obj || info.opacity_channel != 3);
        if (pack) {
            name = fs::path(name).stem().string() + "-" + "RGBA"[info.opacity_channel] +
                   std::to_string(info.opacity_clip) + "-" + asset_name(info.opacity_texture);
        }
        // The animated trail path indexes the original 64x256 mask.
        int cap = mat_name == "VH_BackdropVehicles.Airliner_01.M_AirlinerTrail" ? 256 :
            is_backdrop_texture(obj->package->name(), mat_name) ? max_backdrop : diffuse_cap(mat_name);
        if (campaign && cap != max_diffuse) name = "Backdrop-" + name;
        if (ad.mask) cap = ads::picture_limit(cap, mat_name, chosen);
        if (hardware_srgb || !diffuse_caps.empty())
            name = (hardware_srgb ? "SRGB-" : "Legacy-") + std::to_string(cap) + "-" + name;
        if (auto it = textures.find(name); it != textures.end()) return it->second;
        auto t = source(obj, cap);
        if (ad.mask) t = bake_ad(ad, t, [&](Object* layer) { return source(layer, cap); });
        if (pack) pack_cutout(t, source(info.opacity_texture, cap), info.opacity_channel, info.opacity_clip);
        // Native PC colour blocks already contain sRGB codes, including packed cutout RGB.
        t.hardware_srgb = hardware_srgb && t.srgb && !ad.mask;
        return store(t, name, info, pack);
    }

    int store(const TextureData& t, const std::string& name, const MaterialInfo& info, bool pack) {
        const auto digest = texture_digest(t);
        if (auto hit = texture_hashes.find(digest); hit != texture_hashes.end()) {
            textures.emplace(name, hit->second);
            ++texture_dedups;
            return hit->second;
        }
        std::string error;
        if (!write_vita_texture(t, (dst / name).string(), &error)) throw std::runtime_error(error);
        if (pack) {
            TextureData result;
            std::vector<uint8_t> rgba;
            if (!read_vita_texture((dst / name).string(), &result, &error) || result.mips.empty() ||
                !decode_texture_mip(result.mips.front(), result.format, &rgba, &error))
                throw std::runtime_error("cutout readback: " + error);
            size_t kept = 0;
            for (size_t i = 3; i < rgba.size(); i += 4) kept += rgba[i] >= 128;
            std::printf("Masked %s %s %s.%c UV%d x%.3g,%.3g alpha>=128 %zu/%zu\n",
                        info.name.c_str(), name.c_str(), names().str(info.opacity_texture->name).c_str(),
                        "RGBA"[info.opacity_channel], info.uv_channel, info.uv_scale[0], info.uv_scale[1],
                        kept, rgba.size() / 4);
        }
        const int idx = int(scene.textures.size());
        textures.emplace(name, idx);
        texture_hashes.emplace(digest, idx);
        scene.textures.push_back(name);
        return idx;
    }

    int texture_limit(const MaterialInfo& info, const graph::Program& p, const std::string& name) const {
        const bool backdrop = info.material && info.material->package &&
                              is_backdrop_texture(info.material->package->name(),name);
        const bool directed = std::any_of(p.cubes.begin(),p.cubes.end(),
            [](const auto& read) { return read.second != graph::natural_axes; });
        // The door combines a 1024-square albedo with a 256-square detail
        // repeated four times (SM3 mul before s0). Keep another mip of the
        // composite at arm's length. Do not change the general level cap.
        if (info.material && info.material->path() == "i_Boat.BoatDoor_01.M_BoatDoor_01")
            return std::max(diffuse_cap(name),256);
        // A window mask modulates the directional reflection. Preserve the
        // mask detail in the backdrop instead of averaging whole windows.
        return backdrop ? (directed ? 4 * max_backdrop : max_backdrop) :
                        graph::display_limit(info.material,info.blend,p,diffuse_cap(name));
    }

    static void log_chart_fallback(const std::string& name, const graph::Result& out) {
        if (out.chart_request && !out.image.mips.empty())
            std::cout << "UV chart fallback " << name << ' ' << out.chart_request << " -> " << out.image.width << '\n';
    }

    graph::Result bake(const MaterialInfo& info, const graph::Program& p, const std::string& name,
                       const RenderMesh* mesh, unsigned first, unsigned count, graph::Vec factor, bool encoded, bool shaded,
                       graph::Headroom headroom = graph::Headroom::None, bool hardware_srgb = false) {
        const int cap = texture_limit(info,p,name);
        return graph::bake_section(info,p,[this](Object* tex, int size) { return source(tex,size); },
                                   cap,mesh,first,count,factor,encoded,shaded,headroom,
                                   least_emission,surface_light,hardware_srgb);
    }

    // The optional response to the eye. The VSC and all its vertex colours stay untouched.
    inline static bool mirror_rows = false;
    std::vector<vita::MirrorFrame> frames;
    std::map<int,std::string> reflection_rows;
    std::map<graph::CubeRead, mirror::Half> halves;
    std::set<std::string> mirrored_materials;
    void reflect(int slot, const MaterialInfo& info, const graph::Program& p, const RenderMesh* mesh, unsigned first, unsigned count) {
        const auto& mat = scene.materials.at(slot);
        const auto uv = baked_uv.find(slot);
        if (!mirror_rows || (p.cubes.empty() && p.highlight_node < 0) || !p.complete() || p.color < 0 || p.mirror || uv == baked_uv.end() ||
            (mat.flags & (vita::kMaterialMasked | vita::kMaterialAdditive | vita::kMaterialModulate | vita::kMaterialRunnerVision))) return;
        const auto texture = mat.texture_index < 0 ? "-" : scene.textures.at(mat.texture_index);
        const auto key = mat.name + '\t' + texture;
        if (mirrored_materials.count(key)) return;
        graph::Probe probe;
        const int cap = texture_limit(info,p,mat.name);
        const auto made = graph::bake(p,[&](Object* tex) { return source(tex,cap); },
                                      cap,mesh,first,count,
                                      graph::scalar(1),false,true,0,.5f,nullptr,graph::Headroom::None,false,&probe);
        if (!made.valid || probe.places.empty() || made.uv.channel != uv->second.channel ||
            made.uv.u != uv->second.u || made.uv.v != uv->second.v) return;
        std::vector<const mirror::Half*> pictures;
        for (const auto& cube : p.cubes) {
            auto half = halves.find(cube);
            if (half == halves.end()) half = halves.emplace(cube, mirror::half_of(cube_image(cube.first), 64, cube.second)).first;
            pictures.push_back(&half->second);
        }
        const auto seen = mirror::response(probe, pictures);
        if (seen.moves < .0001f && !seen.look.opacity[2]) return;
        mirrored_materials.insert(key);
        Sha256 hash;
        hash.update(seen.bytes.data(), seen.bytes.size());
        const auto name = "mirror-" + sha256_hex(hash.digest()) + ".sky";
        std::ofstream file(dst / name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(&seen.sky), sizeof seen.sky);
        file.write(reinterpret_cast<const char*>(seen.bytes.data()), std::streamsize(seen.bytes.size()));
        if (!file) throw std::runtime_error("cannot write " + name);
        std::ostringstream row;
        row << std::setprecision(9) << (p.cubes.empty() ? "-" : p.cubes.front().first->path())
            << '\t' << name << '\t' << seen.moves << '\t' << seen.left;
        for (const auto* v : {seen.look.at, seen.look.by, seen.look.mean, seen.look.opacity})
            row << '\t' << v[0] << ' ' << v[1] << ' ' << v[2];
        reflection_rows.emplace(slot,row.str());
    }
    MeCubeImage cube_image(Object* cube) {
        const char* sides[] = {"FacePosX","FaceNegX","FacePosY","FaceNegY","FacePosZ","FaceNegZ"};
        MeCubeImage image;
        for (int f = 0; f < 6; ++f) {
            const ads::Plane plane(source(apt::property(cube,sides[f]).object(),256));
            image.faces[f].side = plane.w;
            for (int y = 0; y < plane.h; ++y) for (int x = 0; x < plane.w; ++x) image.faces[f].pixels.push_back({plane.at(x,y,0),plane.at(x,y,1),plane.at(x,y,2)});
        }
        return image;
    }
    // What each pattern that stands apart costs: me_texture_need --against ranks them.
    void write_patterns() {
        std::map<int, std::map<std::string, size_t>> light;  // bytes of the light charts, by material and level
        for (size_t i = 0; i < scene.draws.size(); ++i) {
            const auto& d = scene.draws[i];
            if (!pattern_keys.count(d.material_index)) continue;
            light[d.material_index][draw_levels.at(i)] += d.lightmap_index < 0 ? 0 : pages.stained_bytes(size_t(d.lightmap_index));
        }
        const auto image = [&](int m) { return scene.textures.at(scene.materials[m].texture_index); };
        std::ofstream out(dst / "patterns.tsv");
        for (const auto& [m, levels] : light) for (const auto& [level, bytes] : levels)
            out << m << '\t' << pattern_keys.at(m) << '\t' << level << '\t' << bytes << '\t'
                << image(m) << '\t' << fs::file_size(dst / image(m)) << '\n';
        if (!out.flush()) throw std::runtime_error("cannot write patterns.tsv");
    }

    // The largest emission that a picture of the film needs. All its pictures and the light map share one.
    float film_emission(const MaterialInfo& info, const graph::Program& p, const std::string& name, const RenderMesh* mesh,
                        unsigned first, unsigned count, bool encoded, bool shaded) {
        auto free = p;
        free.film = nullptr;  // the bake looks for it
        float most = 0;
        const uint32_t pictures = screens.find(p.film)->pictures, step = std::max(1u, pictures / 24);
        for (screens.at = 0; screens.at < pictures; screens.at += step)
            most = std::max(most, bake(info,free,name,mesh,first,count,graph::scalar(1),encoded,shaded).emission);
        screens.at = 0;
        return most;
    }

    // The film of the surface whose first picture is `still`. False: only that picture stays.
    bool make_film(const MaterialInfo& info, const graph::Program& p, const std::string& name, const RenderMesh* mesh, unsigned first,
                   unsigned count, graph::Vec factor, bool encoded, bool shaded, graph::Headroom headroom,
                   const graph::Result& still, std::string& rule) {
        const auto& source = *screens.find(p.film);
        std::unique_ptr<ScreenFilmWriter> film;
        const auto drop = [&](const char* why) {
            ++diagnostics;
            rule += std::string(" diagnostic=film-") + why;
            screens.at = 0;
            filming = false;
            film_layers.clear();
            return false;
        };
        filming = true;
        for (screens.at = 0; screens.at < source.pictures; ++screens.at) {
            const auto out = bake(info,p,name,mesh,first,count,factor,encoded,shaded,headroom);
            if (!out.valid || out.image.mips.empty() || out.image.format != TextureFormat::DXT1) return drop("not-baked");
            if (out.emission != still.emission || out.gain != still.gain || out.uv.channel != still.uv.channel ||
                out.uv.u != still.uv.u || out.uv.v != still.uv.v) return drop("changes-its-light");
            const auto& mip = out.image.mips.front();
            if (!film) film = std::make_unique<ScreenFilmWriter>(mip.width, mip.height, source.rate,
                (source.loops ? kScreenFilmLoops : 0) | (source.starts ? kScreenFilmStarts : 0), p.film->path());
            if (!film->add(mip.data)) return drop("size");
        }
        screens.at = 0;
        filming = false;
        film_layers.clear();
        const auto bytes = film->finish();
        Sha256 hash;
        hash.update(bytes.data(), bytes.size());
        film_file = sha256_hex(hash.digest()).substr(0, 16);
        fs::create_directories(screens_out);
        const auto part = screens_out / (film_file + ".part");
        std::ofstream file(part, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        file.close();
        if (!file) throw std::runtime_error("cannot write " + part.string());
        fs::rename(part, screens_out / (film_file + ".film"));
        rule += " film=" + film_file;
        std::cout << "film " << name << ' ' << film_file << ' ' << bytes.size() << " bytes, " << source.pictures << " pictures\n";
        return true;
    }

    // A surface whose whole colour is a multiple of the colour that a scene moves: one image and a tint follow it exactly.
    struct Tint {
        vita::MeMaterialLook look;
        graph::Program white;  // with that colour at one
    };
    std::optional<Tint> moving_tint(Object* obj, const MaterialInfo& info, const graph::Program& p,
                                    const std::map<std::string, std::set<std::array<float, 3>>>& moved, const RenderMesh* mesh,
                                    unsigned first, unsigned count, graph::Settings settings) {
        if (!p.complete() || p.color < 0 || p.glow >= 0 || p.fades || info.blend != MaterialBlend::Opaque) return std::nullopt;
        std::string name;
        for (const auto& [parameter, values] : moved) if (p.colours.count(parameter)) {
            if (!name.empty()) return std::nullopt;
            name = parameter;
        }
        if (name.empty()) return std::nullopt;
        settings.keep_dark = true;
        std::vector<float> colour[3];
        Tint out;
        for (int i = 0; i < 3; ++i) {
            settings.colours[name] = {float(i),float(i),float(i),1};
            auto with = graph::Compiler(obj,settings).compile(info.blend);
            const int cap = 64;
            const auto image = graph::bake(with,[&](Object* tex) { return source(tex,cap); },cap,mesh,first,count,
                                           graph::scalar(1),false,false,0,.5f,&colour[i]);
            if (!image.valid) return std::nullopt;
            if (i == 1) out.white = std::move(with);
        }
        if (colour[0].size() != colour[1].size() || colour[1].size() != colour[2].size()) return std::nullopt;
        for (size_t i = 0; i < colour[0].size(); ++i)
            if (colour[0][i] > 1e-5f || std::abs(colour[2][i]-2*colour[1][i]) > 1e-4f*std::max(1.f,colour[2][i])) return std::nullopt;
        for (int k = 0; k < 3; ++k) out.look.scalars.push_back({name + '.' + "rgb"[k],1,p.colours.at(name)[k]});
        out.look.tint = true;
        return out;
    }

    // The part of the surface in `slot` that the picture of a mirror gives. No draw uses it: the renderer adds it.
    void add_mirror(const MaterialInfo& info, const graph::Program& p, const RenderMesh* mesh, unsigned first, unsigned count,
                    bool light, size_t slot) {
        std::string why;
        const auto part = me::mirrors::part(p, &why);
        if (part && info.blend != MaterialBlend::Opaque && info.blend != MaterialBlend::Masked) why = "mirror-on-a-blended-surface";
        const auto at = int(scene.materials.size());
        vita::SceneMaterial mat;
        std::string rule = " mirror-of=" + std::to_string(slot);
        const auto base = baked_uv.find(int(slot));
        if (part && why.empty() && (base == baked_uv.end() || !lower_added(info,part->factor,mesh,first,count,mat,rule,&base->second))) why = "mirror-not-baked";
        if (const auto uv = baked_uv.find(at); why.empty() && mat.texture_index >= 0 &&
            (uv == baked_uv.end() || uv->second.channel != base->second.channel || uv->second.u != base->second.u ||
             uv->second.v != base->second.v)) why = "mirror-repeats-otherwise";  // they share the vertices
        if (!why.empty()) {
            baked_uv.erase(at);
            ++diagnostics;
            rules.at(slot) += " diagnostic=" + why;
            return;
        }
        auto mirror = level_mirrors->at(p.mirror);
        mirror.lit = part->lit && light;
        vita::MeMaterialLook look;
        look.mirror = mirror.text();
        mat.name = look.name(scene.materials.at(slot).name, slot);
        std::cout << "mirror " << mat.name << ' ' << p.mirror->path() << '\n';
        emission.push_back(0);
        rules.push_back("graph" + rule);
        scene.materials.push_back(std::move(mat));
    }

    // The other looks of the material in `slot` follow it. No draw uses them: the game swaps them in.
    void add_looks(const std::vector<MaterialState>& states, const MaterialInfo& info, const RenderMesh* mesh,
                   unsigned first, unsigned count, bool shaded, bool runner) {
        const auto slot = scene.materials.size()-1;
        const auto base = scene.materials.back();
        for (const auto& s : states) {
            vita::SceneMaterial mat;
            mat.name = base.name;
            mat.flags = base.flags & 0x3fu;
            std::string rule = " look-of=" + std::to_string(slot);
            const auto at = int(scene.materials.size());
            emission.push_back(0);
            // lower writes the film of this look. Keep the authored film
            // for the original material, even if a look fails to bake.
            std::string authored_film;
            authored_film.swap(film_file);
            const bool made = lower(info,s.program,mesh,first,count,shaded,runner,mat,rule);
            auto look = s.look;
            if (!look.scalars.empty()) look.film = film_file;
            film_file = std::move(authored_film);
            const auto uv = baked_uv.find(at), base_uv = baked_uv.find(int(slot));
            // They share the vertices, so the image must repeat in the same way.
            if (!made || emission.back() != emission.at(slot) || uv == baked_uv.end() || base_uv == baked_uv.end() ||
                uv->second.channel != base_uv->second.channel || uv->second.u != base_uv->second.u ||
                uv->second.v != base_uv->second.v) {
                if (look.fade > 0) throw std::runtime_error(base.name + ": incompatible crossfade UV or emission");
                emission.pop_back();
                baked_uv.erase(at);
                ++diagnostics;
                rules.back() += " diagnostic=look-not-baked";
                continue;
            }
            mat.name = look.name(base.name,slot);
            rules.push_back("graph" + rule);
            scene.materials.push_back(std::move(mat));
            ++looks;
        }
    }

    bool lower(const MaterialInfo& info, const graph::Program& p, const RenderMesh* mesh,
               unsigned first, unsigned count, bool shaded, bool runner, vita::SceneMaterial& mat, std::string& rule) {
        if (!p.error.empty()) {
            ++diagnostics;
            rule += " diagnostic=" + p.error;
        }
        // Keep the existing paired near/far wire cutout, dynamic effects,
        // and simple colour/tint paths. A scalar edge is never a direct RGB sample.
        if (!p.complete() || (p.color < 0 && p.alpha < 0)) {
            // Every simplified material says why.
            if (p.error.empty()) {
                ++diagnostics;
                rule += p.code.empty() ? " diagnostic=blend-not-compiled" : " diagnostic=no-colour-input";
            }
            return false;
        }
        if ((graph::streams(p,4) & graph::view_input) || p.emitter) {
            ++diagnostics;
            rule += p.emitter ? " diagnostic=runtime-emitter" : " diagnostic=runtime-view";
            return false;
        }
        // A disconnected mask can still serialize MaskA (e.g. M_BD_16_04).
        // It has full coverage. Keep the dedicated wire and authored cutout
        // paths, but never let a stale mask selector expose packed RGB.
        if (p.masked && p.alpha < 0 &&
            (info.opacity_texture || !p.control_only(info.texture))) {
            ++diagnostics;
            rule += " diagnostic=cutout-by-texture-only";
            return false;
        }
        if (graph::direct_runner(info,p,mesh)) return false;
        const bool vertex_lit = mat.flags & vita::kMaterialVertexLight;
        graph::Vec factor = graph::scalar(1);
        if (p.color >= 0 && p.alpha < 0 && p.glow < 0 && info.blend == MaterialBlend::Opaque) {
            const auto& root = p.code[p.color];
            const auto same_sample = [&](int id) { return graph::same_sample(info,p,mesh,id); };
            if (same_sample(p.color)) return false;
            auto tinted = mat;
            tinted.texture_index = info.texture ? 0 : -1;
            apply_diffuse_tint(tinted,info);
            if (!vertex_lit && tinted.has_base_tint()) {
                if (!info.texture && !root.streams) return false;
                if (root.op == graph::Op::Multiply) {
                    auto same_color = [&](int id) {
                        if (p.code[id].op == graph::Op::Mask && p.code[id].b == 7) id = p.code[id].a;
                        const auto& c = p.code[id];
                        return c.op == graph::Op::Constant &&
                               std::equal(c.value.begin(),c.value.begin()+3,tinted.loi_color);
                    };
                    if ((same_sample(root.a) && same_color(root.b)) ||
                        (same_sample(root.b) && same_color(root.a))) return false;
                    std::copy_n(tinted.loi_color,3,factor.begin());
                } else if (highlights && !runner) {
                    // Diffuse colour plus highlight: the slot keeps the part of the tint that no image can hold.
                    for (int k = 0; k < 3; ++k) factor[k] = std::max(1.f,tinted.loi_color[k]);
                }
            }
        }
        // The mips of a program that fades are images of their own: they cannot share a gain.
        const bool room = highlights && !p.fades &&
                          (info.blend == MaterialBlend::Opaque || info.blend == MaterialBlend::Masked);
        std::optional<graph::Spread> apart;
        // The light chart of an atlas takes the rest.
        int size = pattern_size;
        const auto key = mesh && drawn_mesh && info.material ? pattern_key(info.material,drawn_mesh,first) : std::string();
        if (!chosen.empty()) {
            const auto it = chosen.find(key);
            size = it == chosen.end() ? 0 : it->second;
        }
        if (size && !key.empty() && !has_looks && shaded && !vertex_lit && !runner && info.blend == MaterialBlend::Opaque) {
            apart = graph::spread(p,[&](Object* tex) { return source(tex,1024); },*mesh,first,count);
            if (apart) {
                char text[64];
                std::snprintf(text,sizeof text," spread-error=%.3f density=%.0f,%.0f",apart->error,apart->stain.density[0],apart->stain.density[1]);
                rule += text;
                if (apart->error > .1f) apart.reset();
            }
            // Never a worse picture than the usual one: both beside the material itself.
            if (apart) {
                const auto full = [&](Object* tex) { return source(tex,1024); };
                const int cap = is_backdrop_texture(info.material->package->name(),mat.name) ? max_backdrop : max_diffuse;
                std::vector<float> linear;
                const auto usual = graph::bake(p,[&](Object* tex) { return source(tex,cap); },cap,mesh,first,count,graph::scalar(1),false,shaded,0,.5f,&linear);
                const float before = graph::distance(p,full,*mesh,first,count,usual,linear);
                const auto pattern = graph::bake(apart->pattern,[&](Object* tex) { return source(tex,size); },size,mesh,first,count,graph::scalar(1),false,shaded,0,.5f,&linear);
                const float after = graph::distance(p,full,*mesh,first,count,pattern,linear,&apart->stain);
                char text[64];
                std::snprintf(text,sizeof text," gap=%.4f,%.4f",before,after);
                rule += text;
                if (!(after < before)) apart.reset();
            }
        }
        const auto headroom = !room ? graph::Headroom::None : vertex_lit ? graph::Headroom::Encoded : graph::Headroom::Linear;
        auto out = apart ? graph::bake(apart->pattern,[&](Object* tex) { return source(tex,size); },size,mesh,
                                       first,count,factor,false,shaded,0,.5f,nullptr,headroom)
                         : bake(info,p,mat.name,mesh,first,count,factor,vertex_lit || runner,shaded,headroom,
                                srgb_textures && !vertex_lit && !runner && !p.film && !has_looks && shaded &&
                                (info.blend == MaterialBlend::Opaque || info.blend == MaterialBlend::Masked));
        if (apart) {
            if (!out.valid) throw std::runtime_error(mat.name+": a pattern without an image");
            if (apart->stain.paint) stains.emplace(int(scene.materials.size()),apart->stain);
            pattern_keys.emplace(int(scene.materials.size()),key);
            rule += " pattern-apart";
        }
        if (p.glow >= 0 && (!out.valid || (shaded && out.emission == 0))) {
            // Nothing to add, or the base colour alone may still fit the
            // UVs of this mesh.
            if (!out.valid) {
                ++diagnostics;
                rule += " diagnostic=unbaked-emission";
            }
            auto base = p;
            base.glow = -1;
            return lower(info,base,mesh,first,count,shaded,runner,mat,rule);
        }
        if (!out.valid) {
            ++diagnostics;
            rule += " diagnostic=unrepresentable-UV-or-value";
            return false;
        }
        baked_uv.emplace(int(scene.materials.size()),out.uv);
        if (p.glow >= 0) {
            emission.back() = out.emission;
            char text[32];
            std::snprintf(text,sizeof text," emission=%.4g",out.emission);
            rule += text;
            ++glowing;
        }
        if (out.image.mips.empty()) {
            mat.flags |= vita::SceneMaterial::kBaseTint;
            std::copy_n(out.solid.begin(),3,mat.loi_color);
            rule += " solid";
        } else {
            if (factor != graph::scalar(1)) {
                mat.flags |= vita::SceneMaterial::kBaseTint;
                std::copy_n(factor.begin(),3,mat.loi_color);
            }
            graph::describe_image(mat,out,rule);
            const bool bc3 = out.image.format == TextureFormat::DXT5;
            auto name = "Graph-" + sha256_hex(texture_digest(out.image)) + ".vtex";
            mat.texture_index = store(out.image,name,info,false);
            ++baked;
            if (p.film && !screens_out.empty())
                make_film(info,p,mat.name,mesh,first,count,factor,vertex_lit || runner,shaded,headroom,out,rule);
            if (bc3 && !p.masked) ++coverage;
        }
        if (out.opacity) {
            mat.flags |= vita::kMaterialConstantOpacity | (uint32_t(*out.opacity*255+.5f)<<8);
            if (mat.opacity()>=.98f) rule += " opacity=saturated-authored";
            ++scalar_alpha;
        }
        log_chart_fallback(mat.name,out);
        if (out.averaged) {
            ++diagnostics;
            rule += std::string(" diagnostic=averaged-") + out.averaged;
        }
        return true;
    }

    // A beam of light: its texture is made for its own program, and its numbers go to the flags.
    bool lower_beam(const beam::Match& m, const MaterialInfo& info, const graph::Program& p, const RenderMesh* mesh,
                    unsigned first, unsigned count, vita::SceneMaterial& mat, std::string& rule) {
        const auto fields = beam::pack(m.light);
        const char* why = !fields ? "beam-value" : !mesh ? "beam-without-tangents" : nullptr;
        for (unsigned i = first; !why && i < first+count; ++i) {
            const auto& v = mesh->vertices.at(mesh->indices.at(i));
            for (float x : {v.u, v.v}) if (!(x >= -.002f && x <= 1.002f)) why = "beam-UV-range";
        }
        if (why) {
            ++diagnostics;
            rule += std::string(" diagnostic=") + why;
            if (!fields) rule += " wall=" + std::to_string(m.light.wall) + " eye=" + std::to_string(m.light.eye) +
                                 " strength=" + std::to_string(m.light.strength);
            return false;
        }
        const ads::Plane one(source(p.textures.at(m.first.texture), max_diffuse));
        const bool cone = m.light.kind == beam::Kind::Cone;
        std::optional<ads::Plane> two;
        if (!beam::shaft(m.light.kind)) two.emplace(source(p.textures.at(m.second.texture), max_diffuse));
        auto image = beam::pack_layers(one, m.first.channel, two ? &*two : nullptr, m.second.channel);
        image.clamp_v = m.first.clamp_v;
        mat.texture_index = store(image, "Beam-" + sha256_hex(texture_digest(image)) + ".vtex", info, false);
        mat.flags = vita::SceneMaterial::kBaseTint | vita::kMaterialVertexLight | *fields;
        std::copy(m.color.begin(), m.color.end(), mat.loi_color);
        char text[96];
        std::snprintf(text, sizeof text, " beam %s wall=%g eye=%g strength=%g",
                      cone ? "cone" : m.light.kind == beam::Kind::Plane ? "plane" :
                      m.light.kind == beam::Kind::AnimatedPlane ? "animated-plane" :
                      m.light.kind == beam::Kind::Card ? "card" : "shaft",
                      m.light.wall, m.light.eye, m.light.strength);
        rule += text;
        ++beam_materials;
        return true;
    }

    bool lower_decal(const MaterialInfo& info, const graph::Program& p, const RenderMesh* mesh,
                     unsigned first, unsigned count, vita::SceneMaterial& mat, std::string& rule) {
        const auto load = [&](Object* tex) { return source(tex, max_diffuse); };
        const auto factor = bake_decal_factor(p, load, max_diffuse, mesh, first, count, rule);
        if (!factor.valid) return false;
        const int at = int(scene.materials.size());
        baked_uv.emplace(at, factor.uv);
        if (factor.brightens) decals.brightening.insert(at);
        decal_look(mat);
        mat.texture_index = store(factor.image, "Graph-" + sha256_hex(texture_digest(factor.image)) + ".vtex", info, false);
        return true;
    }

    // Two sliding copies of one picture, multiplied. The numbers go behind the name of the material.
    bool lower_waves(const MaterialInfo& info, const graph::Program& p, vita::SceneMaterial& mat, std::string& rule) {
        const auto m = waves::match(p);
        if (!m) return false;
        const auto load = [&](Object* tex) { return source(tex, max_diffuse); };
        auto out = graph::bake(m->picture, load, max_diffuse, nullptr, 0, 0);
        graph::Vec factor = graph::scalar(1);
        for (int k = 0; k < 3; ++k) factor[k] = out.peak[k];
        if (out.valid) out = graph::bake(m->picture, load, max_diffuse, nullptr, 0, 0, factor);
        if (!out.valid || out.image.mips.empty()) return false;
        mat.flags = vita::SceneMaterial::kBaseTint;
        for (int k = 0; k < 3; ++k) mat.loi_color[k] = m->light[k] * factor[k] * factor[k];  // the picture counts twice
        mat.texture_index = store(out.image, "Graph-" + sha256_hex(texture_digest(out.image)) + ".vtex", info, false);
        baked_uv.emplace(int(scene.materials.size()), out.uv);
        mat.name = waves::name(mat.name, m->sheet);
        rule += " sliding-waves";
        ++added_light;
        return true;
    }

    // Any other additive surface that does not depend on the eye: its light is an image.
    bool lower_added(const MaterialInfo& info, const graph::Program& p, const RenderMesh* mesh,
                     unsigned first, unsigned count, vita::SceneMaterial& mat, std::string& rule,
                     const MaterialCoordinates* shared_uv = nullptr, int cap = 0) {
        const bool live = graph::streams(p,4) & graph::view_input;
        if (!p.complete() || p.color < 0 || p.emitter || live) {
            ++diagnostics;
            rule += " diagnostic=" + (!p.error.empty() ? p.error : p.color < 0 ? "no-colour-input" :
                                      p.emitter ? "runtime-emitter" : "runtime-view");
            return false;
        }
        if (!cap) cap = max_diffuse;
        auto load = [&](Object* tex) { return source(tex, cap); };
        int chart_channel = -1;
        const auto bake_factor = [&](graph::Vec scale) {
            return graph::bake(p, load, cap, mesh, first, count, scale, false, true, 0, .5f,
                               nullptr, graph::Headroom::None, false, nullptr, chart_channel);
        };
        auto out = bake_factor(graph::scalar(1));
        if (shared_uv && mesh && out.valid && !out.image.mips.empty() &&
            shared_uv->u == 1 && shared_uv->v == 1 &&
            (out.uv.channel != shared_uv->channel || out.uv.u != 1 || out.uv.v != 1)) {
            chart_channel = shared_uv->channel;
            out = bake_factor(graph::scalar(1));
        }
        graph::Vec factor = graph::scalar(1);
        for (int k = 0; k < 3; ++k) factor[k] = out.peak[k];
        // Light may be brighter than one, or very dim. Give each channel the full range of the image.
        if (out.valid && !out.image.mips.empty()) out = bake_factor(factor);
        if (!out.valid) {
            ++diagnostics;
            rule += " diagnostic=unrepresentable-UV-or-value";
            return false;
        }
        baked_uv.emplace(int(scene.materials.size()), out.uv);
        mat.flags = vita::SceneMaterial::kBaseTint;  // light maps and vertex light have no part in it
        for (int k = 0; k < 3; ++k) mat.loi_color[k] = out.image.mips.empty() ? out.solid[k] : factor[k];
        if (!out.image.mips.empty())
            mat.texture_index = store(out.image, "Graph-" + sha256_hex(texture_digest(out.image)) + ".vtex", info, false);
        rule += " added-light";
        if (p.sheen) {
            ++diagnostics;
            rule += " diagnostic=additive-reflected-light-dropped";
        }
        log_chart_fallback(mat.name,out);
        if (out.averaged) {
            ++diagnostics;
            rule += std::string(" diagnostic=averaged-") + out.averaged;
        }
        ++added_light;
        return true;
    }

    // The mean of the light that an unlit surface gives.
    std::optional<graph::Vec> mean_light(const graph::Program& p, const RenderMesh* mesh, unsigned first, unsigned count) {
        const auto out = graph::bake(p, [&](Object* tex) { return source(tex, max_diffuse); }, max_diffuse, mesh, first, count);
        if (!out.valid || out.image.mips.empty()) return std::nullopt;
        const ads::Plane plane(out.image, ads::Plane::Source::CookedGraph);
        graph::Vec sum{0,0,0,1};
        for (int y = 0; y < plane.h; ++y) for (int x = 0; x < plane.w; ++x)
            for (int k = 0; k < 3; ++k) sum[k] += plane.at(x,y,k) / float(plane.w * plane.h);
        return sum;
    }

    const MaterialInfo& look_of(Object* obj) {
        auto [entry, added] = materials.try_emplace(obj);
        if (added) entry->second = resolve(obj);
        return entry->second;
    }

    void lower_emission(const MaterialInfo& info, const graph::Program& p, const RenderMesh* mesh,
                        unsigned first, unsigned count, vita::SceneMaterial& mat, std::string& rule) {
        using E = vita::DepthEmission;
        auto surface = std::make_shared<vita::SurfaceEffect>();
        auto& e = surface->emission;
        e.rate = p.depth_fade;
        int a = p.color, b = p.glow;
        int extra = -1;
        if (p.code.at(b).op==graph::Op::Add && p.code[b].streams!=p.code[a].streams) {
            extra = p.code[b].b;
            b = p.code[b].a;
        }
        const auto& root = p.code.at(b);
        const auto same = [&](int x, int y) { return x==y || p.code[x]==p.code[y]; };
        if (root.op==graph::Op::Multiply) {
            if (same(a,b)) {
                e.mode = E::Shared;
                a = root.a;
                b = root.b;
            } else if (same(root.a,a) || same(root.b,a)) {
                e.mode = E::Product;
                b = same(root.a,a) ? root.b : root.a;
            }
        }
        const int slot = int(scene.materials.size());
        const auto image = [&](int id, float& gain) {
            auto part = p;
            part.color = id;
            part.glow = part.emission = -1;
            std::vector<float> rgb;
            auto out = graph::bake(part,[&](Object* tex) { return source(tex,max_diffuse); },max_diffuse,
                                    mesh,first,count,graph::scalar(1),false,true,0,.5f,&rgb);
            if (!out.valid || out.image.mips.empty() || out.averaged)
                throw std::runtime_error(mat.name+": cannot separate emission UVs");
            log_chart_fallback(mat.name,out);
            gain = std::max(1.f,*std::max_element(rgb.begin(),rgb.end()));
            if (gain>1) {
                for (auto& x : rgb) x/=gain;
                out.image=encode_linear_bc1("Graph",std::move(rgb),out.image.width,out.image.height);
            }
            const auto name = "Graph-" + sha256_hex(texture_digest(out.image)) + ".vtex";
            return EmittingLayer{out.uv,store(out.image,name,info,false)};
        };
        const auto base = image(a,e.base);
        mat.texture_index = base.texture;
        baked_uv.emplace(slot,base.uv);
        const auto second = image(b,e.image);
        e.texture = second.texture;
        emitting.emplace(slot,second);
        if (extra>=0) {
            const auto term = image(extra,e.extra);
            if (term.uv.channel!=base.uv.channel || term.uv.u!=base.uv.u || term.uv.v!=base.uv.v)
                throw std::runtime_error(mat.name+": third UV in depth emission");
            e.addition = term.texture;
        }
        mat.surface = surface;
        rule += " clip-z-emission=" + std::to_string(e.rate) + " mode=" + std::to_string(e.mode);
        ++glowing;
    }

    int material(Object* obj, bool lit, bool shaded, Object* loi_actor, const RenderMesh* mesh,
                 unsigned first, unsigned count, bool static_section = false) {
        auto [entry, added] = materials.try_emplace(obj);
        auto& info = entry->second;
        if (added) info = resolve(obj);
        const bool loi = loi_actor && info.has_loi_strength && info.has_loi_color;
        if (loi) ++loi_draws;
        const auto ad = ad_material(info);
        vita::SceneMaterial mat;
        mat.name = obj ? obj->path() : "None";
        if (lit) mat.flags |= vita::kMaterialVertexLight;
        const bool roof = mat.name == "M_Rooftops.M_C_RooftopsMat_01";
        const bool dome = is_baked_dome(mat.name);
        const bool special = roof || dome || ad.mask ||
                             mat.name == "VH_BackdropVehicles.Airliner_01.M_AirlinerTrail";
        if (!settable) settable = settable_scalars(lk);
        if (!colours) colours = settable_colours(lk, &scalar_tracks);
        const auto moved = colours->find(obj);
        auto [prog, compile] = programs.try_emplace(obj);
        if (compile && !special && obj &&
            (info.blend == MaterialBlend::Opaque || info.blend == MaterialBlend::Translucent ||
             info.blend == MaterialBlend::Masked || info.blend == MaterialBlend::Modulate ||
             info.blend == MaterialBlend::Additive)) {
            graph::Settings settings;
            settings.mirror = sky_light;
            settings.sky = sky;
            settings.film = [](Object* t) { return screens.find(t) != nullptr; };
            settings.reflects = reflects;
            settings.keep_dark = settable->count(obj) != 0 || moved != colours->end();  // Kismet may light it
            if (highlights) settings.load = [this](Object* tex) { return source(tex,64); };
            prog->second = graph::Compiler(obj,settings).compile(info.blend);
        }
        const bool multiplies = decals.drawing && info.blend == MaterialBlend::Modulate;
        // The blended pass pulls decals towards the eye and preserves the receiver's depth.
        const bool decal_pass = multiplies || (decals.drawing && (info.blend == MaterialBlend::Masked || info.blend == MaterialBlend::Opaque));
        bool still = !special && obj && !prog->second.complete();
        // An additive graph keeps its Panner for the waves. One that is no wave falls back to the still picture too.
        const bool slides = info.blend == MaterialBlend::Additive && std::any_of(prog->second.code.begin(),prog->second.code.end(),
                                                                                [](const auto& n) { return n.op == graph::Op::Pan; });
        // A blended surface with a soft edge against what stands behind it: the program is whole, but no picture holds the edge.
        const bool soft = !special && obj && info.blend == MaterialBlend::Translucent && prog->second.complete() &&
                          (graph::streams(prog->second,4) & graph::view_input);
        if ((still || slides || soft) && !still_programs.count(obj)) {
            // A surface is one stored picture, so one that slides or turns over its mesh (water, foam, a fan) stands where it
            // begins. Without this a waterfall is a grey wall.
            graph::Settings settings;
            settings.still = true;
            settings.sky = sky;
            if (!multiplies) {
                settings.keep_dark = settable->count(obj) != 0;
                settings.mirror = sky_light;
                settings.film = [](Object* t) { return screens.find(t) != nullptr; };
                settings.reflects = reflects;
                if (highlights) settings.load = [this](Object* tex) { return source(tex,64); };
            }
            const auto it = still_programs.emplace(obj, graph::fullest([&](float away) {
                settings.away = away;
                return graph::Compiler(obj, settings).compile(info.blend);
            })).first;
            if (info.blend == MaterialBlend::Translucent)
                graph::add_moments(it->second, [&](float clock) {
                    settings.clock = clock;
                    return graph::Compiler(obj, settings).compile(info.blend);
                });
        }
        still = still && (multiplies || still_programs.at(obj).complete());
        if (soft) {
            const auto& q = still_programs.at(obj);
            still = q.complete() && !(graph::streams(q,4) & graph::view_input);
        }
        std::optional<graph::Program> fade;
        if (lit && moving_light && !loi && !special && info.blend==MaterialBlend::Opaque &&
            !settable->count(obj) && moved==colours->end()) {
            graph::Settings settings;
            settings.moving_emission=true;
            settings.sky=sky;
            settings.load=[this](Object* tex) { return source(tex,64); };
            settings.highlight=false;
            graph::Compiler compiler(obj,settings);
            if (compiler.emission_fade(diffuse::Inputs::pin(compiler.inputs.base,"EmissiveColor"))) {
                fade=compiler.compile(info.blend);
                if (!fade->complete() || fade->glow<0 || fade->color<0)
                    throw std::runtime_error(mat.name+": incomplete depth emission");
            }
        }
        const auto& p = fade ? *fade : still ? still_programs.at(obj) : prog->second;
        const unsigned used = graph::streams(p,graph::coordinate_count(mesh));
        const bool mixed = (used & graph::vertex_input) || (used & (used-1)) != 0;
        // The renderer shows a surface without light at full brightness.
        const bool lightless = !lit && !shaded && !special && takes_light(obj);
        // A separate light is only emitted for a stationary section. Do not
        // share its diffuse slot with a moving draw of the same material.
        const bool independent = static_section && mesh && shaded && !loi && !decals.drawing &&
            wearing.where.empty() && info.blend == MaterialBlend::Opaque &&
            ((!lit && graph::masked_light(p)) || (graph::directional_windows(p) &&
             is_backdrop_texture(obj->package->name(),mat.name)));
        const unsigned features = used | (fade ? 1u << 28 : 0u) | (decal_pass ? 1u << 31 : 0u) |
            (pattern_size && mixed && shaded && !lit ? 1u << 30 : 0u) | (independent ? 1u << 29 : 0u);
        auto key = std::make_tuple(obj,lit,shaded || (p.glow < 0 && !lightless),loi ? loi_actor : nullptr,
                                   features,mixed ? mesh : nullptr,mixed ? first : 0,
                                   wearing.where.empty() ? std::string() : wearing.where + '|' + wearing.asked);
        auto [it, fresh] = slots.emplace(key,int(scene.materials.size()));
        if (!fresh) return it->second;
        if (ad.mask) ads.insert(obj);
        emission.push_back(ad.emission);
        bool compiled = false, separate_light = false;
        std::string rule;
        std::vector<MaterialState> states;
        std::optional<Tint> tint;
        if (lightless) {
            rule = " diagnostic=no-light";
            ++diagnostics;
        }
        const auto gain = info.blend == MaterialBlend::Modulate ? graph::depth_gain(p) : std::nullopt;
        if (fade) {
            lower_emission(info,p,mesh,first,count,mat,rule);
            compiled=true;
        } else if (water_layers && info.blend == MaterialBlend::Translucent && mesh && water::matches(diffuse::Inputs(obj))) {
            if (mesh->num_tex_coords < 2 || shaded || loi) throw std::runtime_error("water needs two unlit coordinates");
            auto surface = std::make_shared<vita::SurfaceEffect>();
            surface->water = std::make_shared<vita::WaterSheet>(water::lower(diffuse::Inputs(obj), [&](Object* tex) {
                auto image = source(tex, 0);
                const auto pot = [](int v) { return v > 0 && !(v & (v-1)); };
                if (!image.srgb || image.mips.empty() || !pot(image.width) || !pot(image.height) || image.first_mip || image.clamp_v)
                    throw std::runtime_error("incomplete or non-repeating water image " + tex->path());
                std::cout << "water sampler " << tex->path() << " " << image.width << "x" << image.height
                          << " srgb=" << image.srgb << " " << sha256_hex(texture_digest(image)) << '\n';
                return store(image, "Water-" + sha256_hex(texture_digest(image)) + ".vtex", info, false);
            }));
            mat.surface = surface;
            mat.texture_index = surface->water->image[0];
            compiled = true;
            rule += " water-layers-sm3";
        } else if (roof) {
            Object *dirt = nullptr, *mask = nullptr;
            if (!me_roof_inputs(info, dirt, mask)) throw std::runtime_error("unexpected PC roof graph");
            // Forced exports repeat this 8x8 tile across several maps.
            // Share only bit-identical baked BC1 chains, not material names.
            auto roof = bake_roof(source(info.texture), source(dirt), source(mask));
            Sha256 hash;
            for (const auto& mip : roof.mips) hash.update(mip.data.data(), mip.data.size());
            auto [id, insert] = roof_layers.emplace(hash.digest(), int(scene.textures.size()));
            if (insert) {
                const std::string filename = "Roof-" + asset_name(obj);
                std::string why;
                if (!write_vita_texture(roof, (dst / filename).string(), &why)) throw std::runtime_error(why);
                scene.textures.push_back(filename);
            }
            mat.texture_index = id->second;
            info.uv_channel = 1;
            info.uv_scale[0] = info.uv_scale[1] = .125f;
            info.rule = "UV1 lerp(DiffuseMap, Dirtmap, Dirtmap.a * (1-MaskDirt.g))";
        } else if (dome) {
            std::string why;
            if (!mesh) throw std::runtime_error("missing sky mesh");
            auto clouds = source(info.texture, 0);
            auto sky = bake_dome(obj, *mesh, info.texture, clouds);
            if (campaign)
                std::cout << "dome " << obj->package->name() << '#' << obj->export_index + 1 << ' '
                          << mat.name << ' ' << sky.width << 'x' << sky.height << ' '
                          << texture_format_name(sky.format) << " bytes=" << sky.mips.at(0).data.size() << '\n';
            const std::string filename = sky.name + ".vtex";
            if (!write_vita_texture(sky, (dst / filename).string(), &why)) throw std::runtime_error(why);
            mat.texture_index = int(scene.textures.size());
            scene.textures.push_back(filename);
            info.rule = "emissive cloud and dome vertex gradient";
        } else if (const auto scale = graph::vertex_emission(p);
                   scale && info.blend == MaterialBlend::Opaque && mesh && !shaded && !loi &&
                   mesh->vertex_colors.size() == mesh->vertices.size() && glows_only(obj) &&
                   !settable->count(obj) && moved == colours->end()) {
            compiled = true;
            // tex_lit multiplies the two linear samples before the Xbox
            // transfer. Store the RGB multiplier in its ordinary base tint.
            mat.flags = vita::SceneMaterial::kBaseTint;
            std::copy_n(scale->begin(),3,mat.loi_color);
            mat.texture_index = store(red_green_ramp(),"VertexRG.vtex",info,false);
            vertex_emission.insert(it->second);
            rule += " vertex-emission";
        } else if (multiplies) {
            compiled = lower_decal(info,p,mesh,first,count,mat,rule);
            if (still) rule += " diagnostic=still-picture";
            if (!compiled) throw std::runtime_error(mat.name + ": decal not baked" + rule);
        } else if (gain) {
            compiled = true;
            mat.flags = vita::SceneMaterial::kBaseTint;  // no light, no texture
            mat.loi_color[0] = gain->slope;
            mat.loi_color[1] = gain->start;
            char text[64];
            std::snprintf(text,sizeof text," depth gain %.4g from %.4g",gain->slope,gain->start);
            rule += text;
        } else {
            const bool additive = info.blend == MaterialBlend::Additive;
            if (additive && lit && p.complete() && p.sheen && p.color < 0 && p.coverage >= 0 && !loi) {
                // Lit additive cards without emission still reflect light. Use the
                // ordinary static Fresnel estimate and keep their vertex light.
                // ONE + ONE blending needs coverage in RGB, not in texture alpha.
                auto card = graph::Compiler(obj).compile(MaterialBlend::Translucent);
                if (card.complete() && card.color >= 0 && card.alpha >= 0 && card.glow < 0 &&
                    !card.code[card.color].streams && graph::streams(card,4) == 1) {
                    card.color = card.emit({graph::Op::Multiply,card.color,card.select(card.alpha,1)});
                    card.alpha = -1;
                    compiled = lower(info,card,mesh,first,count,shaded,loi,mat,rule);
                    if (compiled) rule += " lit-additive" + card.trace;
                } else compiled = lower_added(info,p,mesh,first,count,mat,rule);
            } else if (additive && !special && obj) {
                auto [known, unseen] = beams.try_emplace(obj);
                if (unseen) known->second = beam::match(prog->second);
                compiled = known->second ? lower_beam(*known->second,info,p,mesh,first,count,mat,rule)
                                         : lower_waves(info,prog->second,mat,rule);
                if (!compiled && !known->second) {
                    still |= slides;
                    compiled = lower_added(info,still ? still_programs.at(obj) : p,mesh,first,count,mat,rule);
                }
            } else if (!special && info.blend != MaterialBlend::Modulate) {
                const auto live = settable->find(obj);
                graph::Settings pictures;
                pictures.sky = sky;
                pictures.still = still;
                if (p.film) {
                    pictures.film = [](Object* t) { return screens.find(t) != nullptr; };
                    pictures.reflects = reflects;
                    pictures.mirror = sky_light;
                }
                if (highlights) pictures.load = [this](Object* tex) { return source(tex,64); };
                tint = moved == colours->end() || loi || lit || shaded ? std::nullopt : moving_tint(obj,info,p,moved->second,mesh,first,count,pictures);
                states = material_states(obj,info.blend,p,live == settable->end() ? nullptr : &live->second,loi,8,pictures,
                                         moved == colours->end() || tint ? nullptr : &moved->second);
                if (moved != colours->end() && !tint && states.empty()) {
                    rule += " diagnostic=colour-of-a-scene-not-baked";
                    ++diagnostics;
                }
                least_emission = 0;
                if (p.timed && states.empty() && screen_times)
                    states = timed_states(obj,info.blend,p,pictures,[this](Object* tex) { return source(tex,64); });
                else if (p.timed && screen_times)
                    screen_crossfades(obj,info.blend,p,pictures,states);
                film_file.clear();
                if (p.film && p.glow >= 0) {
                    if (lit && moving_light) surface_light = moving_light();
                    least_emission = film_emission(info,p,mat.name,mesh,first,count,lit || loi,shaded);
                }
                if (!states.empty() && p.glow >= 0) {
                    if (lit && moving_light) surface_light = moving_light();
                    const bool encoded = lit || loi;
                    float most = bake(info,p,mat.name,mesh,first,count,graph::scalar(1),encoded,shaded).emission;
                    for (const auto& s : states) {
                        const float peak = s.program.film
                            ? film_emission(info,s.program,mat.name,mesh,first,count,encoded,shaded)
                            : bake(info,s.program,mat.name,mesh,first,count,graph::scalar(1),encoded,shaded).emission;
                        most = std::max(most,peak);
                    }
                    least_emission = std::max(least_emission,most);
                }
                has_looks = !states.empty() || tint;
                separate_light = independent && !has_looks;
                if (separate_light) {
                    auto diffuse = p;
                    diffuse.glow = -1;
                    compiled = lower(info,diffuse,mesh,first,count,true,false,mat,rule);
                    if (!compiled) throw std::runtime_error(mat.name + ": cannot cook diffuse under masked emission");
                    rule += " independent-emission";
                } else compiled = lower(info,tint ? tint->white : p,mesh,first,count,shaded,loi,mat,rule);
                if (!compiled) tint.reset();
                if (tint) {
                    auto& scalars = tint->look.scalars;
                    for (int k = 0; k < 3; ++k) {
                        scalars[k].value = mat.has_base_tint() ? mat.loi_color[k] : 1.f;
                        mat.loi_color[k] = scalars[k].value*scalars[k].authored;
                    }
                    mat.flags |= vita::SceneMaterial::kBaseTint;
                }
            }
            if (still && compiled) rule += " diagnostic=still-picture";
            if (!compiled) {
                if (!special && !additive && p.control_only(info.texture) && !info.opacity_texture) {
                    rule += " diagnostic=excluded-control-texture";
                    ++diagnostics;
                } else {
                    if (const char* why = diffuse::not_a_colour(special ? nullptr : info.texture)) {
                        rule += std::string(" diagnostic=not-a-colour ") + why + ' ' + info.texture->path();
                        ++diagnostics;
                    }
                    mat.texture_index = texture(info, mat.name, ad, srgb_textures && shaded &&
                        !lit && !loi && !special && !has_looks && !p.film &&
                        (info.blend == MaterialBlend::Opaque || info.blend == MaterialBlend::Masked));
                }
            } else {
                if (mirrors && !sky_light && mat.texture_index >= 0 && glows_only(obj)) sky_light = mean_light(p,mesh,first,count);
                for (auto* t : p.rgb_inputs) {
                    const char* why = diffuse::not_a_colour(t);
                    if (!why || std::strcmp(why, "normal-map")) continue;  // a graph may tint with a mask
                    rule += " diagnostic=not-a-colour normal-map " + t->path();
                    ++diagnostics;
                }
            }
            if (ad.mask) info.rule = "UV1 billboard colour, dirt, metal and emissive";
        }
        if (decal_pass && !multiplies) mat.flags |= vita::kMaterialTranslucent;
        if (info.two_sided) mat.flags |= vita::kMaterialTwoSided;
        if (loi) {
            scene.flags |= vita::kSceneRunnerActors;
            mat.runner_actor = loi_actor->path();
            mat.flags |= vita::kMaterialRunnerVision;
            std::copy_n(info.loi_color, 3, mat.loi_color);
        }
        switch (info.blend) {
        case MaterialBlend::Masked: mat.flags |= vita::kMaterialMasked; break;
        case MaterialBlend::Translucent: mat.flags |= vita::kMaterialTranslucent; break;
        case MaterialBlend::Additive: mat.flags |= vita::kMaterialAdditive; break;
        case MaterialBlend::Modulate: mat.flags |= vita::kMaterialModulate; break;
        case MaterialBlend::Opaque: break;
        }
        vita::apply_me_opacity(mat, obj);
        const uint32_t before = mat.flags;
        vita::apply_me_runner_lighting(mat, info);
        if (compiled) mat.flags = (mat.flags & ~0xff0000u) | (before & 0xff0000u);  // the grey is in the image
        if (!compiled && !ad.mask) me::apply_diffuse_tint(mat, info);
        if (!compiled && info.blend==MaterialBlend::Translucent && p.alpha>=0)
            rule += " coverage=runtime-or-unbaked";
        const auto coordinates=baked_uv.find(it->second);
        const auto uv=coordinates==baked_uv.end() ? graph::coordinates(info,mesh) : coordinates->second;
        if (!mat.surface) graph::surface_effect(mat,obj,uv,still && !p.rolls && !p.film,
                              [this](Object* texture){ return source(texture,128); },rule);
        rules.push_back((compiled ? "graph" : info.rule) + rule);
        // A simplified material cooks, but does not look like the PC one.
        if (const auto at = rule.find("diagnostic="); survey && at != std::string::npos)
            survey.add(obj && obj->package ? obj->package->name() : "-", "material", mat.name, rule.substr(at));
        if (!wearing.where.empty()) {
            auto name = wearing;
            name.path = mat.name;
            mat.name = name.name();
        }
        scene.materials.push_back(std::move(mat));
        if (compiled && separate_light) {
            auto diffuse = p;
            diffuse.glow = -1;
            reflect(int(scene.materials.size())-1,info,diffuse,mesh,first,count);
        } else if (compiled && !fade) reflect(int(scene.materials.size())-1,info,p,mesh,first,count);
        if (compiled) add_looks(states,info,mesh,first,count,shaded,loi);
        // The base of a material has a sky for the picture of its mirror when the map stands behind a menu, or black. The two looks
        // of the mirror need the picture itself.
        graph::Settings plain;
        plain.sky = sky;
        plain.film = [](Object* t) { return screens.find(t) != nullptr; };
        plain.reflects = reflects;
        plain.still = still;
        if (highlights) plain.load = [this](Object* tex) { return source(tex,64); };
        std::optional<graph::Program> behind_menu;
        if (compiled && sky_light && !special && obj) {
            plain.keep_dark = settable->count(obj) != 0;
            behind_menu = graph::Compiler(obj,plain).compile(info.blend);
        }
        const auto& glass = behind_menu ? *behind_menu : p;
        if (compiled && glass.mirror) {
            // Under the picture the surface has its own colour only: the highlights of the sun would stand over the picture as a
            // grey veil. The surface keeps them for a console that draws no mirrors.
            plain.keep_dark = settable->count(obj) != 0;
            plain.highlight = false;
            MaterialState under;
            under.program = graph::Compiler(obj,plain).compile(info.blend);
            under.look.mirror = "UNDER";
            if (states.empty() && !under.program.same(p)) add_looks({under},info,mesh,first,count,shaded,loi);
            add_mirror(info,glass,mesh,first,count,!glows_only(obj),size_t(it->second));
        }
        if (compiled && info.blend == MaterialBlend::Translucent && states.empty() && !tint && !loi &&
            !glass.mirror && film_file.empty() &&
            !(before & vita::kMaterialConstantOpacity) && !settable->count(obj)) {
            vita::MeMaterialLook look;
            look.opacity = opacity_track(obj, scalar_tracks);
            if (!look.opacity.empty()) {
                const auto slot = size_t(it->second);
                vita::SceneMaterial entry;
                entry.name = look.name(scene.materials[slot].name, slot);
                rules.push_back("opacity look-of=" + std::to_string(slot));
                emission.push_back(0);
                scene.materials.push_back(std::move(entry));
            }
        }
        if (compiled && !film_file.empty()) {
            // No draw uses it: it says which film the surface shows.
            const size_t slot = size_t(it->second);
            auto shows = scene.materials.at(slot);
            vita::MeMaterialLook look;
            look.film = film_file;
            shows.name = look.name(shows.name, slot);
            emission.push_back(emission.at(slot));
            rules.push_back("film-of=" + std::to_string(slot));
            scene.materials.push_back(std::move(shows));
        }
        film_file.clear();
        if (tint) {
            const auto slot = size_t(it->second);
            auto entry = scene.materials[slot];  // no draw uses it: it tells the game what the colour is multiplied by
            entry.name = tint->look.name(entry.name,slot);
            rules.push_back("tint look-of=" + std::to_string(slot));
            emission.push_back(0);
            scene.materials.push_back(std::move(entry));
            ++tinted;
        }
        if (separate_light) {
            auto light = p;
            light.color = light.emission = p.glow;
            light.glow = -1;
            vita::SceneMaterial added;
            added.name = obj->path() + ".EmissiveColor";
            std::string how;
            if (!lower_added(info,light,mesh,first,count,added,how,nullptr,texture_limit(info,p,obj->path())))
                throw std::runtime_error(added.name + ": cannot cook masked emission");
            added.flags |= vita::kMaterialAdditive;
            if (info.two_sided) added.flags |= vita::kMaterialTwoSided;
            const int slot = int(scene.materials.size());
            light_pass.emplace(it->second,slot);
            glowing_slots.insert(slot);
            rules.push_back("graph" + how);
            emission.push_back(0);
            scene.materials.push_back(std::move(added));
        }
        least_emission = 0;
        has_looks = false;
        surface_light = .5f;
        return it->second;
    }

    void emit(const std::string& level, const std::vector<RenderVertex>& verts,
              const std::vector<uint32_t>& indices, uint32_t first, uint32_t count, Object* mat,
              const Transform* pose, const MeLightMap* light = nullptr, int channel = 0,
              const RenderMesh* mesh = nullptr, Object* loi_actor = nullptr,
              int light_slot = -1, bool static_section = false) {
        if (!count) return;
        if (glows_only(mat)) light = nullptr;
        const bool vertex = light && light->type == MeLightMap::Type::Vertex;
        vita::SceneDraw draw;
        draw.flags = pose ? 0 : 1;
        draw.first_vertex = uint32_t(scene.vertices.size());
        draw.first_index = uint32_t(scene.indices.size());
        draw.index_count = count;
        const bool shaded = light && light->type != MeLightMap::Type::None;
        if (light_slot >= 0) draw.material_index = light_slot;
        else draw.material_index = material(mat,vertex,shaded,loi_actor,mesh,first,count,static_section);
        const bool is_beam = scene.materials.at(draw.material_index).is_beam();
        const bool gradient = vertex_emission.count(draw.material_index) != 0;
        if (is_beam && !beam::plane(beam::unpack(scene.materials.at(draw.material_index).flags).kind))
            beam_draws.push_back(scene.draws.size());
        if (glows_only(mat) || is_beam) glowing_slots.insert(draw.material_index);
        const auto& info = materials.at(mat);
        const auto channels = unsigned(graph::coordinate_count(mesh));
        const auto baked_it = baked_uv.find(draw.material_index);
        const auto coord = baked_it == baked_uv.end() ? graph::coordinates(info,mesh) : baked_it->second;
        const auto& p = programs.at(mat);
        const auto layer = emitting.find(draw.material_index);
        const auto& effect = scene.materials.at(draw.material_index).surface;
        provenance << scene.draws.size() - joining << '\t' << level << '\t'
                   << (mat && mat->package ? mat->package->name() : "-") << '\t'
                   << (mat ? mat->export_index+1 : 0) << '\t' << draw.material_index << '\t'
                   << coord.channel << '\t' << coord.u << '\t' << coord.v << '\t'
                   << (info.blend == MaterialBlend::Translucent) << '\t' << p.fresnel << '\t'
                   << p.reflection << '\t'
                   << rules.at(draw.material_index) << p.trace
                   << (effect && effect->motion.active() ? " moving_surfaces" : "") << '\n';
        int uv = coord.channel;
        if (uv && unsigned(uv) >= channels) {
            // The St1 combined trees share the single-UV tree mask layout.
            if (!mesh || channels != 1 || uv != 1 || !info.opacity_texture ||
                (info.name != "M_TreeA_Leaves_White_01" && info.name != "M_TreeA_Branch_01" &&
                 !(campaign && info.name == "M_TreeA_Leaves_White_04")))
                throw std::runtime_error(info.name + ": missing colour or mask UV channel");
            uv = 0;
            std::cout << "UV alias " << info.name << " 1 -> 0\n";
        }
        std::vector<int32_t> local(verts.size(), -1);
        for (size_t j = first; j < size_t(first) + count; ++j) {
            const uint32_t id = indices.at(j);
            int32_t& index = local.at(id);
            if (index < 0) {
                if (draw.vertex_count >= 65535) throw std::runtime_error("section exceeds local index limit");
                index = int32_t(draw.vertex_count++);
                const auto& src = verts[id];
                const auto pos = pose ? pose->point(src.pos) : src.pos;
                const float xyz[] = {pos.x, pos.y, pos.z};
                for (int k = 0; k < 3; ++k) {
                    if (!std::isfinite(xyz[k])) throw std::runtime_error("nonfinite world coordinate");
                    scene.bounds_min[k] = std::min(scene.bounds_min[k], xyz[k]);
                    scene.bounds_max[k] = std::max(scene.bounds_max[k], xyz[k]);
                }
                vita::SceneVertex v;
                v.x = pos.x; v.y = pos.y; v.z = pos.z;
                // On a BSP the second pair is the place in the light map. Only the light reads it.
                const auto pair = [&](int c) {
                    return c == 0 ? std::array{src.u, src.v} : c == 1 ? std::array{src.u2, src.v2} : mesh->uv(id, c);
                };
                const auto shift = mesh ? std::array{0.f, 0.f}
                                              : bsp_uv_shift(verts[indices[j - (j - first) % 3]], coord.u, coord.v);
                v.u = float_to_half(pair(uv)[0] * coord.u - shift[0]);
                v.v = float_to_half(pair(uv)[1] * coord.v - shift[1]);
                if (effect && effect->water) {
                    const auto n = pose ? pose->normal(src.normal) : src.normal;
                    const auto pack = [](float x) { return uint8_t(std::clamp(x*127.5f + 128.f, 0.f, 255.f)); };
                    v.u = float_to_half(src.u); v.v = float_to_half(src.v);
                    v.u2 = float_to_half(src.u2); v.v2 = float_to_half(src.v2);
                    v.nx = pack(n.x); v.ny = pack(n.y); v.nz = pack(n.z);
                } else if (is_beam) {
                    const auto n = pose ? pose->normal(src.normal) : src.normal;
                    const auto t = pose ? pose->direction(src.tangent) : src.tangent;
                    const auto packed = beam::pack(beam::Corner{src.u, src.v, {n.x, n.y, n.z}, {t.x, t.y, t.z}, {}});
                    std::memcpy(reinterpret_cast<uint8_t*>(&v) + 12, packed.data(), packed.size());
                } else if (gradient) {
                    vertex_colour_uv(v,mesh->vertex_colors.at(id));
                } else if (vertex) vertex_light(v, *light, id, emission.at(draw.material_index));
                else if (light && light->type == MeLightMap::Type::Atlas) {
                    v.u2 = float_to_half(pair(channel)[0]);
                    v.v2 = float_to_half(pair(channel)[1]);
                }
                if (layer != emitting.end()) {
                    const auto& q=layer->second.uv;
                    const auto xy=pair(q.channel);
                    emission_uv[scene.vertices.size()]={float_to_half(xy[0]*q.u),float_to_half(xy[1]*q.v)};
                }
                if (mirror_rows && !is_beam) {
                    struct { Vec3 normal, tangent; float side; } frame;
                    frame.normal = pose ? pose->normal(src.normal) : src.normal;
                    frame.tangent = pose ? pose->direction(src.tangent) : src.tangent;
                    {   // The binormal points along V of the first channel.
                        const auto* t = &indices[j - (j - first) % 3];
                        const auto at = [&](int c) { const auto q = verts[t[c]].pos; return pose ? pose->point(q) : q; };
                        const auto a = at(0), b = at(1), c = at(2);
                        const float e[3] = {b.x-a.x,b.y-a.y,b.z-a.z}, f[3] = {c.x-a.x,c.y-a.y,c.z-a.z};
                        const auto &p = verts[t[0]], &q = verts[t[1]], &r = verts[t[2]];
                        const float s1 = q.u-p.u, t1 = q.v-p.v, s2 = r.u-p.u, t2 = r.v-p.v, area = s1*t2-s2*t1;
                        const auto &n = frame.normal, &x = frame.tangent;
                        const float y[3] = {n.y*x.z-n.z*x.y,n.z*x.x-n.x*x.z,n.x*x.y-n.y*x.x};
                        float dot = 0;
                        for (int k = 0; k < 3; ++k) dot += (f[k]*s1-e[k]*s2)*(area < 0 ? -1.f : 1.f)*y[k];
                        frame.side = dot < 0 ? -1.f : 1.f;
                    }
                    const double n[3] = {frame.normal.x, frame.normal.y, frame.normal.z}, t[3] = {frame.tangent.x, frame.tangent.y, frame.tangent.z};
                    frames.resize(scene.vertices.size()+1);
                    frames.back() = me::mirror::turn(n, t, frame.side);
                }
                scene.vertices.push_back(v);
                if (emitted_normals) emitted_normals->push_back(pose ? pose->normal(src.normal) : src.normal);
            }
            scene.indices.push_back(uint16_t(index));
            if (pose && pose->mirrored && (j - first) % 3 == 2)
                std::iter_swap(scene.indices.end() - 1, scene.indices.end() - 2);
        }
        if (!joining) draw_levels.push_back(level);
        scene.draws.push_back(draw);
    }

    void caster(Object* mat, const std::vector<RenderVertex>& vertices, const std::vector<uint32_t>& indices,
                size_t first, size_t count, const Transform* pose) {
        auto [it, fresh] = materials.try_emplace(mat);
        if (fresh) it->second = resolve(mat);
        if (!count || it->second.blend != MaterialBlend::Opaque) return;
        gathering->add(count, [&](size_t i) {
            const auto& p = vertices.at(indices.at(first + i)).pos;
            return pose ? pose->point(p) : p;
        }, it->second.two_sided, pose && pose->mirrored);
    }

    // The last draw is made of these objects. It is always drawn when one of them is.
    void reach(const std::vector<Object*>& objects) {
        for (auto* obj : objects) if (!reaches.count(obj)) return;
        for (auto it = objects.begin(); it != objects.end(); ++it) {
            if (std::find(objects.begin(), it, *it) != it) continue;
            const auto& r = reaches.at(*it);
            std::ostringstream row;
            row << '\t' << r.centre[0] << '\t' << r.centre[1] << '\t' << r.centre[2] << '\t' << r.distance << '\n';
            reach_rows << scene.draws.size() - 1 << row.str();
            if (!beam_draws.empty() && beam_draws.back() == scene.draws.size() - 1) beam_reach[beam_draws.back()] = row.str();
        }
    }

    // Every mesh that an action can give to actors of its level, once: where the first of them stands, with its light.
    // The live scene shows it for each actor that wears it (core/scene_binding.h).
    void collect_bodies(Object* op) {
        const auto targets = mesh_targets(op);
        auto* body = targets.empty() ? nullptr : value<Object*>(op, "NewStaticMesh", PropKind::Object);
        if (!body) return;
        for (auto* actor : targets) {
            auto* mesh = me_primary_mesh(actor);
            SceneBinding ignored;
            if (actor->package != op->package || !mesh || mesh->outer != actor || !capture_scene_binding(mesh, &ignored)) {
                std::cout << "body left out: " << body->path() << " for " << actor->path() << '\n';
                continue;
            }
            const auto materials = value<ScriptArray>(mesh, "Materials", PropKind::Array);
            for (int i = 0; i < materials.num; ++i)
                if (static_cast<Object**>(materials.data)[i])
                    std::cout << "body with a material of its actor: " << actor->path() << '\n';
            const auto pose = local_pose(mesh);
            const auto [it, fresh] = bodies.try_emplace(std::pair<Object*, Object*>{actor->outer, body}, pose);
            if (fresh) component(mesh, body);
            else if (it->second != pose)
                std::cout << "body at another place in its actor: " << actor->path() << '\n';
        }
    }

    // The loose mesh that an action of the level makes, once for the level, where it is made and with the light of that place.
    void collect_piece(Object* action) {
        if (!action->props || (action->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) || !apt::is_a(action, "SeqAct_ActorFactory")) return;
        auto* factory = apt::property(action, "Factory").object();
        auto* body = apt::property(factory, "StaticMesh").object();
        auto* type = body ? me_made_class(factory) : nullptr;
        auto* shape = type ? apt::property(type->cdo, "StaticMeshComponent").object() : nullptr;
        if (!shape) return;
        auto* place = me_factory_place(action);
        if (!place || place->package != action->package) {
            std::cout << "piece left out: " << body->path() << " of " << action->path() << '\n';
            return;
        }
        if (!bodies.try_emplace({place->outer, body}).second) return;
        const Piece piece{factory, place, piece_pose(place, value<Vec3>(factory, "DrawScale3D", PropKind::Struct))};
        component(shape, body, piece);
        std::cout << "piece " << body->path() << " of " << action->path() << " at " << piece.pose.m[12] << ' ' << piece.pose.m[13] << ' '
                  << piece.pose.m[14] << '\n';
    }
    struct Piece {
        Object *factory, *place;
        Transform pose;
    };
    static Transform piece_pose(Object* place, const Vec3& scale) {
        const auto at = value<Vec3>(place, "Location", PropKind::Struct);
        const auto turn = value<Rot3>(place, "Rotation", PropKind::Struct);
        const float s[3] = {scale.x, scale.y, scale.z};
        Transform out;
        collision_rot_axes(turn.pitch, turn.yaw, turn.roll, out.m, out.m + 4, out.m + 8);
        for (int k = 0; k < 3; ++k) for (int j = 0; j < 3; ++j) out.m[4*k+j] *= s[k];
        out.m[12] = at.x, out.m[13] = at.y, out.m[14] = at.z;
        out.mirrored = s[0] * s[1] * s[2] < 0;
        return out;
    }

    // What the matrix of the actor does not hold.
    static std::array<float, 13> local_pose(Object* mesh) {
        const auto t = value<Vec3>(mesh, "Translation", PropKind::Struct), s = value<Vec3>(mesh, "Scale3D", PropKind::Struct),
                   v = value<Vec3>(mesh->outer, "PrePivot", PropKind::Struct),
                   a = value<Vec3>(mesh->outer, "DrawScale3D", PropKind::Struct);
        const auto r = value<Rot3>(mesh, "Rotation", PropKind::Struct);
        return {t.x, t.y, t.z, s.x, s.y, s.z, v.x, v.y, v.z, value<float>(mesh, "Scale", PropKind::Float),
                float(r.pitch), float(r.yaw) + float(r.roll) * 65536.f, a.x * a.y * a.z < 0 ? -1.f : 1.f};
    }
    std::map<std::pair<Object*, Object*>, std::array<float, 13>> bodies;  // level and mesh

    void component(Object* obj, Object* body = nullptr, const std::optional<Piece>& piece = {}) {
        auto* asset = body ? body : value<Object*>(obj, "StaticMesh", PropKind::Object);
        if (!asset || !obj->outer || !obj->outer->cls) { ++absent; return; }
        const auto owner = obj->outer->cls->name;
        const auto array = value<ScriptArray>(obj, "Materials", PropKind::Array);
        if (array.num > 0) ++override_lists;
        override_slots += array.num;
        for (int i = 0; i < array.num; ++i)
            if (static_cast<Object**>(array.data)[i]) ++non_null_slots;
        SceneBinding binding;
        const auto& level = (piece ? piece->place : obj)->package->name();
        if (piece) {
            binding.level = piece->place->outer->path();
            std::copy_n(piece->pose.m, 16, binding.baked_actor);
        }
        const bool bound = piece || capture_scene_binding(obj, &binding);
        if (body) {
            binding.actor = SceneBinding::any_actor;
            binding.component = body->path();
        }
        // Keep other dynamic actors in the audit, with ordinary unbound draws.
        const bool mobile = bound || (campaign && apt::is_a(obj->outer, "DynamicSMActor"));
        if (gathering && mobile) return;
        const bool hidden_game = body || flag(obj, "HiddenGame") || flag(obj->outer, "bHidden");
        if ((!mobile && hidden_game) || owner == names().make("CameraActor")) {
            ++hidden;
            return;
        }
        auto& mesh = meshes[asset];
        std::string why;
        if (!mesh.ok && !load_static_mesh(lk, asset, &mesh, &why))
            throw std::runtime_error(asset->path() + ": " + why);
        std::vector<MeLightMap> lods;
        auto* light_source = obj->export_index < 0 ? obj->archetype : obj;
        if (!gathering && !body && !read_me_lightmaps(lk, light_source, &lods, &why)) throw std::runtime_error(obj->path() + ": " + why);
        const auto* light = lods.empty() ? nullptr : &lods[0];
        const auto channel = mesh.lightmap_channel;
        if (light && light->type == MeLightMap::Type::Atlas &&
            (channel < 0 || uint32_t(channel) >= mesh.num_tex_coords))
            throw std::runtime_error(asset->path() + ": missing lightmap UV channel");
        if (light && light->type == MeLightMap::Type::Vertex) {
            if (light->directional.size() != mesh.vertices.size())
                throw std::runtime_error(obj->path() + ": FLightMap1D count differs from LOD0");
            ++vertex_lit;
        }
        const auto first_draw = scene.draws.size(), first_vertex = scene.vertices.size();
        const Transform pose = piece ? piece->pose : Transform(obj);
        const float distance = value<float>(obj, "CachedCullDistance", PropKind::Float);
        if (!gathering && !mobile && distance > 0) {
            const auto c = pose.point(mesh.bounds_origin);
            reaches[obj] = {0, {c.x, c.y, c.z}, distance};
        }
        if (!gathering && !body && strip::physx_group(obj->outer) == strip::Group::Remove) {
            strip::Box box;
            for (const auto& v : mesh.vertices) box.add(pose.point(v.pos));
            replacements.emplace_back(box, obj->path());
        }
        size_t waiting = 0;
        std::vector<size_t> other_draws;  // of the materials that the surface does not start with
        const bool loi_actor = flag(obj->outer, "bLOIObject");
        if (loi_actor) ++loi_actors;
        for (const auto& s : mesh.sections) {
            Object* mat = s.material;
            if (array.data && s.source_index >= 0 && s.source_index < array.num) {
                auto* replacement = static_cast<Object**>(array.data)[s.source_index];
                if (replacement) { mat = replacement; ++overrides; }
            }
            mat = diffuse::surface_material(lk,mat);
            if (gathering) {
                caster(mat, mesh.vertices, mesh.indices, s.first_index, s.index_count, &pose);
                continue;
            }
            const auto kind = light ? light->type : MeLightMap::Type::None;
            if (!mobile && !loi_actor && s.index_count && kind != MeLightMap::Type::Atlas && wire_mesh(mat)) {
                Panel panel{obj, mat, &mesh, s.first_index, s.index_count, s.source_index, pose, {}, {}};
                if (kind == MeLightMap::Type::Vertex) panel.light = *light;
                for (uint32_t i = 0; i < s.index_count; ++i)
                    panel.box.add(pose.point(mesh.vertices[mesh.indices[s.first_index + i]].pos));
                panels[obj->package->name()].push_back(std::move(panel));
                ++waiting;
                continue;
            }
            if (campaign && !body && s.index_count && (mobile || apt::is_a(mat, "MaterialInstance")))
                list_mutable(obj, mat, s.source_index, hidden_game);
            const auto draw_section = [&](Object* mat) {
                RenderMesh local;
                const auto& src = dome_section_mesh(mat, mesh, local);
                const auto* used = light;
                Mover mover;
                MeLightMap dark;
                if (mobile && s.index_count && (!light || light->type == MeLightMap::Type::None) && takes_light(mat)) {
                    dark = black_light(src.vertices.size());
                    used = &dark;
                    mover = {lit_actor(obj, mesh, pose), scene.vertices.size(), {}, level, (piece ? piece->factory : obj)->path()};
                    emitted_normals = &mover.normals;
                    moving_light = [&] {
                        std::vector<Vec3> at, normals;
                        for (uint32_t i = s.first_index; i < s.first_index + s.index_count; ++i) {
                            const auto& v = src.vertices[src.indices[i]];
                            at.push_back(pose.point(v.pos));
                            normals.push_back(pose.normal(v.normal));
                        }
                        return typical_light(mover, at, normals);
                    };
                }
                if (mobile && s.index_count) moving_draws.insert(scene.draws.size());
                drawn_mesh = asset;
                emit(level, src.vertices, src.indices, s.first_index, s.index_count,
                     mat, &pose, used, channel, &src, loi_actor ? obj->outer : nullptr, -1, !mobile);
                if (s.index_count) {
                    reach({obj});
                    const auto pass = light_pass.find(scene.draws.back().material_index);
                    if (pass != light_pass.end()) {
                        emit(level, src.vertices, src.indices, s.first_index, s.index_count,
                             mat, &pose, used, channel, &src, nullptr, pass->second);
                        reach({obj});
                    }
                }
                drawn_mesh = nullptr;
                if (emitted_normals) movers.push_back(std::move(mover));
                emitted_normals = nullptr;
                moving_light = nullptr;
            };
            const auto* asked = mobile && s.index_count && !body ? wears(obj, s.source_index) : nullptr;
            if (asked) wearing = {{}, obj->package->name() + '|' + obj->path() + '|' + std::to_string(s.source_index), {}};
            draw_section(mat);
            if (asked) for (auto* other : *asked) {
                Object* worn_material = other ? other : diffuse::surface_material(lk,s.material);
                if (worn_material == mat) continue;
                wearing.asked = other ? other->path() : "None";
                draw_section(worn_material);
                other_draws.push_back(scene.draws.size() - 1);
                ++worn_draws;
            }
            wearing = {};
        }
        if (gathering) return;
        if (scene.draws.size() == first_draw && !waiting) throw std::runtime_error(obj->path() + ": empty mesh");
        // The lamps of a scene ask for the channels while the game runs. Most meshes have the ones of a common wall, and the
        // PC gives those to a mesh whose channels nobody set, unless it moves.
        const uint32_t channels = mobile ? moving_channels(obj) : lighting_channels(obj), common = channel_bits(obj, {"BSP", "Static"});
        const bool unset = !apt::property(obj, "LightingChannels").field("bInitialized").flag();
        unset_channels += unset;
        if ((mobile || !unset) && (!channels || channels & ~common)) {
            if (channels >> 24) throw std::runtime_error(obj->path() + ": lighting channels past the flags of a draw");
            for (size_t j = first_draw; j < scene.draws.size(); ++j) scene.draws[j].flags |= vita::scene_channel_flags(channels);
            own_channels += scene.draws.size() - first_draw;
        }
        if (bound) {
            for (size_t j = first_draw; j < scene.draws.size(); ++j) {
                scene.draws[j].binding_index = int32_t(scene.bindings.size());
                if (hidden_game) scene.draws[j].flags |= vita::kSceneInitiallyHidden;
            }
            scene.bindings.push_back(std::move(binding));
        }
        auto glows = [&](const vita::SceneDraw& d) { return glowing_slots.count(d.material_index) != 0; };
        if (light && light->type == MeLightMap::Type::Atlas &&
            !std::all_of(scene.draws.begin() + first_draw, scene.draws.end(), glows)) {
            prepare_planes(*light);
            pages.bind_mesh(scene, *light, asset->path() + " UV" + std::to_string(channel) + " " + obj->path(),
                            first_vertex, first_draw, emission, stains);
            for (size_t j = first_draw; j < scene.draws.size(); ++j)
                if (glows(scene.draws[j])) scene.draws[j].lightmap_index = -1;
            ++atlas_lit;
        }
        if (!body && !piece) decals.project(obj, mesh.vertices, mesh.indices, 0, mesh.indices.size(), &pose);
        if (!body) decals.follow(obj, first_draw, bound ? int32_t(scene.bindings.size()) - 1 : -1);
        for (const auto j : other_draws) scene.draws[j].flags |= vita::kSceneInitiallyHidden;
        ++placed;
    }

    // The materials that Kismet puts on this section, null when it leaves it alone.
    const std::vector<Object*>* wears(Object* mesh, int section) {
        if (!campaign) return nullptr;
        if (!worn) worn = worn_materials(lk);
        const auto it = worn->find({mesh, section});
        return it == worn->end() ? nullptr : &it->second;
    }

    void list_mutable(Object* obj, Object* mat, int section, bool hidden_game) {
        mutable_draws << scene.draws.size() - joining << '\t' << obj->package->name() << '\t'
                      << obj->outer->export_index + 1 << '\t' << obj->outer->path() << '\t'
                      << obj->export_index + 1 << '\t' << obj->path() << '\t' << section << '\t'
                      << (mat && mat->package ? mat->package->name() : "-") << '\t'
                      << (mat ? mat->export_index + 1 : 0) << '\t' << (mat ? mat->path() : "-")
                      << '\t' << hidden_game << '\n';
    }

    // One draw for each straight fence. See me_wire_mesh.h.
    void emit_wire_meshes() {
        if (!panels.empty() && !settable) settable = settable_scalars(lk);
        for (const auto& [level, all] : panels) {
            std::vector<strip::Box> boxes;
            for (const auto& panel : all) boxes.push_back(panel.box);
            const auto fences = wire::fences(boxes, [&](size_t i, size_t k) {
                auto *a = all[i].material, *b = all[k].material;
                return all[i].light.has_value() == all[k].light.has_value() &&
                       (a == b || (!settable->count(a) && !settable->count(b) && programs.at(a).same(programs.at(b))));
            });
            for (const auto& fence : fences) {
                for (const auto i : fence) {
                    const auto& panel = all[i];
                    joining = i != fence[0];
                    if (campaign && apt::is_a(panel.material, "MaterialInstance"))
                        list_mutable(panel.component, panel.material, panel.section, false);
                    emit(level, panel.mesh->vertices, panel.mesh->indices, panel.first, panel.count,
                         all[fence[0]].material, &panel.pose, panel.light ? &*panel.light : nullptr, panel.mesh->lightmap_channel, panel.mesh);
                    if (std::exchange(joining, false)) wire::join_last_draw(scene);
                }
                std::vector<Object*> joined;
                for (const auto i : fence) joined.push_back(all[i].component);
                reach(joined);
            }
            std::cout << "wire meshes: " << level << " panels=" << all.size() << " draws=" << fences.size() << '\n';
        }
    }

    // A placed skeletal actor of a PhysX group. Only the plastic strip doors become scenery: strip_doors() below.
    void hanging(Object* actor) {
        const auto group = strip::physx_group(actor);
        auto* component = apt::property(actor, "SkeletalMeshComponent").object();
        auto* asset = component ? apt::property(component, "SkeletalMesh").object() : nullptr;
        if (gathering || group == strip::Group::None || !asset || flag(actor, "bHidden") || flag(component, "HiddenGame"))
            return;
        auto& mesh = cloth_meshes[asset];
        std::string why;
        if (!mesh.ok && !load_skeletal_mesh(lk, asset, &mesh, &why)) throw std::runtime_error(asset->path() + ": " + why);
        const Transform pose(component);
        const auto basis = quat_from_rot({mesh.rot_origin[0], mesh.rot_origin[1], mesh.rot_origin[2]});
        const auto& o = mesh.mesh_origin;
        const auto to_world = [&](const Vec3& p) { return pose.point(quat_rotate(basis, {p.x + o.x, p.y + o.y, p.z + o.z})); };
        auto cloth = strip::cloth(asset, mesh, to_world);
        if (group == strip::Group::Remove) {
            strip::Box box;
            for (const auto& p : cloth.at) box.add(p);
            replacements.emplace_back(box, actor->path());
            return;
        }
        if (!flag(component, "bEnableClothSimulation") || mesh.sections.size() != 1) return;
        auto* mat = mesh.sections[0].material;
        if (auto* own = apt::property(component, "Materials").element(0).object()) mat = own;
        auto& [actors, shapes] = cloths[actor->package->name()];
        actors.push_back({component, mat, &mesh, pose});
        shapes.push_back(std::move(cloth));
    }

    // The one PhysX extra that the port draws. The strips hang at rest and are scenery: no actor, no collision.
    // The strips of one door share a draw, so a door sorts as one pane among the other panes. A mesh with a second
    // set of UVs has a stain over the whole door there: it needs its own image.
    void emit_strip_doors() {
        for (const auto& [level, entry] : cloths) {
            const auto& [actors, shapes] = entry;
            for (const auto& door : strip::doors(shapes)) {
                strip::Box box;
                std::map<std::pair<Object*, uint32_t>, std::vector<size_t>> groups;
                for (const auto i : door) {
                    for (const auto& p : shapes[i].at) box.add(p);
                    groups[{actors[i].material, actors[i].mesh->num_uv_sets}].push_back(i);
                }
                const auto stands = std::find_if(replacements.begin(), replacements.end(),
                                                 [&](const auto& r) { return r.first.meets(box); });
                if (stands != replacements.end()) {
                    std::cout << "strip door left out: " << actors[door[0]].component->path() << " meets " << stands->second << '\n';
                    continue;
                }
                // The export order, not the order of the pointers.
                std::map<size_t, const std::vector<size_t>*> parts;
                for (const auto& [_, members] : groups) parts.emplace(members.front(), &members);
                for (const auto& [_, members] : parts) emit_strips(level, actors, shapes, *members, parts.size() > 1);
                ++strip_doors;
            }
        }
    }

    void emit_strips(const std::string& level, const std::vector<Hanging>& actors, const std::vector<strip::Cloth>& shapes,
                     const std::vector<size_t>& members, bool stained) {
        auto* mat = actors[members[0]].material;
        auto& door = door_meshes.emplace_back();
        door.num_tex_coords = std::min(actors[members[0]].mesh->num_uv_sets, 2u);
        door.lightmap_channel = int(door.num_tex_coords) - 1;  // where the parts do not overlap, for the bake
        for (const auto i : members) {
            const auto& [component, _, mesh, pose] = actors[i];
            const auto basis = quat_from_rot({mesh->rot_origin[0], mesh->rot_origin[1], mesh->rot_origin[2]});
            const auto base = uint32_t(door.vertices.size());
            for (size_t v = 0; v < mesh->vertices.size(); ++v) {
                const auto& src = mesh->vertices[v];
                RenderVertex out;
                out.pos = shapes[i].at[v];
                out.normal = pose.normal(quat_rotate(basis, src.normal));
                out.tangent = pose.direction(quat_rotate(basis, src.tangent));
                out.u = src.u;
                out.v = src.v;
                if (mesh->num_uv_sets > 1) {
                    const auto& uv = mesh->extra_uvs.at(v * (mesh->num_uv_sets - 1));
                    out.u2 = uv[0];
                    out.v2 = uv[1];
                }
                door.vertices.push_back(out);
            }
            for (size_t j = 0; j < mesh->indices.size(); j += 3) {
                const auto* t = &mesh->indices[j];
                for (const int k : {0, pose.mirrored ? 2 : 1, pose.mirrored ? 1 : 2}) door.indices.push_back(base + t[k]);
            }
        }
        auto* component = actors[members[0]].component;
        const Transform in_place;
        const bool lit = takes_light(mat);
        const auto dark = black_light(door.vertices.size());
        Mover mover;
        if (lit) {
            mover = {lit_actor(component, door, in_place), scene.vertices.size(), {}, level, component->path()};
            emitted_normals = &mover.normals;
            moving_light = [&] {
                std::vector<Vec3> at, normals;
                for (const auto id : door.indices) {
                    at.push_back(door.vertices[id].pos);
                    normals.push_back(door.vertices[id].normal);
                }
                return typical_light(mover, at, normals);
            };
        }
        std::cout << "strip door " << component->path() << " draw=" << scene.draws.size() << " actors=" << members.size()
                  << " vertices=" << door.vertices.size() << " triangles=" << door.indices.size() / 3 << '\n';
        // The player walks through a door, and the bright rims of the strips are thin: twice the usual size.
        // The images of a door with a stain are large already.
        const int usual = std::exchange(max_diffuse, stained ? max_diffuse : 2 * max_diffuse);
        emit(level, door.vertices, door.indices, 0, uint32_t(door.indices.size()), mat, &in_place,
             lit ? &dark : nullptr, 0, &door);
        max_diffuse = usual;
        if (lit) movers.push_back(std::move(mover));
        emitted_normals = nullptr;
        moving_light = nullptr;
    }

    // The PC blends a wire mesh that takes a coarser pattern with distance. As a cutout its thin wires are gone
    // from the smaller mips, so blend it here too: fade_mips() puts the coarser pattern in them.
    MaterialInfo resolve(Object* mat) {
        auto info = resolve_material(lk, mat);
        if (!mat || info.blend != MaterialBlend::Masked) return info;
        auto* base = diffuse::Inputs(mat).base;
        if (!base || value<uint8_t>(base, "BlendMode", PropKind::Byte) != uint8_t(MaterialBlend::Translucent)) return info;
        graph::Settings settings;
        settings.depth = 0;
        settings.sky = sky;
        auto mesh = graph::Compiler(mat, settings).compile(MaterialBlend::Translucent);
        if (!mesh.complete() || !mesh.fades || mesh.alpha < 0 || !mesh.code[mesh.alpha].streams ||
            (graph::streams(mesh, 4) & (graph::view_input | graph::vertex_input))) return info;
        info.blend = MaterialBlend::Translucent;
        info.opacity_texture = nullptr;
        info.two_sided = flag(base, "TwoSided");
        info.rule = "wire mesh";
        programs.insert_or_assign(mat, std::move(mesh));
        return info;
    }

    bool wire_mesh(Object* mat) {
        auto [entry, added] = materials.try_emplace(mat);
        if (added) entry->second = resolve(mat);
        const auto it = programs.find(mat);
        return it != programs.end() && it->second.fades;
    }

    bool takes_light(Object* mat) {
        auto [entry, added] = materials.try_emplace(mat);
        if (added) entry->second = resolve(mat);
        const auto blend = entry->second.blend;
        return mat && (blend == MaterialBlend::Opaque || blend == MaterialBlend::Masked) && !glows_only(mat);
    }

    // A solid surface that only emits: a light map would dim it.
    bool glows_only(Object* mat) {
        if (!mat) return false;
        auto [it, fresh] = emitters.try_emplace(mat);
        if (fresh) {
            auto [entry, added] = materials.try_emplace(mat);
            if (added) entry->second = resolve(mat);
            const auto blend = entry->second.blend;
            it->second = (blend == MaterialBlend::Opaque || blend == MaterialBlend::Masked) && diffuse::only_emits(mat);
        }
        return it->second;
    }

    LitActor lit_actor(Object* component, const RenderMesh& mesh, const Transform& pose) const {
        LitActor out;
        out.channels = moving_channels(component);
        const auto* environment = value<Object*>(component, "LightEnvironment", PropKind::Component);
        if (!environment) environment = value<Object*>(component, "LightEnvironment", PropKind::Object);
        out.environment = environment && flag(environment, "bEnabled");
        if (out.environment) {
            const auto glow = value<std::array<float, 4>>(environment, "AmbientGlow", PropKind::Struct);
            for (int k = 0; k < 3; ++k) out.glow[k] = std::max(0.f, glow[k]);
            out.mean = !flag(environment, "bSynthesizePointLight") && !flag(environment, "bSynthesizeSHLight");
        }
        Vec3 lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
        for (const auto& v : mesh.vertices) {
            const auto p = pose.point(v.pos);
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        out.centre = {(lo.x+hi.x)/2, (lo.y+hi.y)/2, (lo.z+hi.z)/2};
        return out;
    }

    void place_light(Object* actor) {
        auto* c = value<Object*>(actor, "LightComponent", PropKind::Component);
        if (!c) c = value<Object*>(actor, "LightComponent", PropKind::Object);
        if (!c || !flag(c, "bEnabled")) return;
        using Kind = PlacedLight::Kind;
        PlacedLight l;
        if (apt::is_a(c, "SkyLightComponent")) l.kind = Kind::Sky;
        else if (apt::is_a(c, "DirectionalLightComponent")) l.kind = Kind::Directional;
        else if (apt::is_a(c, "SpotLightComponent")) l.kind = Kind::Spot;
        else if (!apt::is_a(c, "PointLightComponent")) return;
        // FColor is stored B, G, R, A and is an sRGB colour.
        auto linear = [&](const char* colour, const char* brightness, Light3& out) {
            const auto packed = value<std::array<uint8_t, 4>>(c, colour, PropKind::Struct);
            for (int k = 0; k < 3; ++k)
                out[k] = atlas_sample(packed[2-k]) * value<float>(c, brightness, PropKind::Float);
        };
        linear("LightColor", "Brightness", l.color);
        if (l.kind == Kind::Sky) linear("LowerColor", "LowerBrightness", l.lower);
        l.origin = value<Vec3>(actor, "Location", PropKind::Struct);
        const auto rot = value<Rot3>(actor, "Rotation", PropKind::Struct);
        float axis[3];
        rot_to_vector(rot.pitch, rot.yaw, axis);
        l.direction = {axis[0], axis[1], axis[2]};
        l.radius = value<float>(c, "Radius", PropKind::Float);
        l.falloff = value<float>(c, "FalloffExponent", PropKind::Float);
        const float outer = std::clamp(value<float>(c, "OuterConeAngle", PropKind::Float), 0.f, 89.f);
        const float inner = std::clamp(value<float>(c, "InnerConeAngle", PropKind::Float), 0.f, outer);
        l.outer = std::cos(outer * 3.14159265f/180);
        l.inner = std::cos(inner * 3.14159265f/180);
        l.channels = lighting_channels(c);
        l.composite = lighting_channels(c, true);
        l.shadows = flag(c, "CastShadows") && flag(c, "CastStaticShadows");
        l.movable = apt::is_a(actor, "PointLightMovable") || apt::is_a(actor, "SpotLightMovable");
        auto& target = gathering ? *gathering : local;
        target.placed_lights << actor->path() << '\t' << apt::type_name(c) << '\t' << l.origin.x << '\t' << l.origin.y
                      << '\t' << l.origin.z << '\t' << l.radius << '\t' << l.falloff << '\t' << l.channels << '\t'
                      << l.composite << '\t' << l.shadows << '\t' << l.color[0] << '\t' << l.color[1] << '\t'
                      << l.color[2] << '\n';
        target.lights.push_back(l);
    }

    // The light at a point of a moving mesh, and how many lights share a channel with it.
    std::function<Light3(const Vec3&, const Vec3&)> mover_lights(const Mover& m, size_t& met) const {
        std::vector<const MoverLights*> sources;
        if (chapter) {
            for (const auto& name : chapter->neighbours.at(m.level))
                sources.push_back(&chapter->maps.at(name));
        } else sources.push_back(&local);
        std::vector<PlacedLight> lights;
        for (const auto* source : sources)
            for (const auto& light : source->lights)
                // Never bake the load-time pose of a movable light into a depth-faded surface.
                if (meets(light, m.actor) && !(light.movable && emission_uv.count(m.first_vertex)))
                    lights.push_back(light);
        met = lights.size();
        return [sources, lights = std::move(lights), actor = m.actor,
                seen = std::map<const PlacedLight*, bool>{}](const Vec3& at, const Vec3& normal) mutable {
            auto clear = [&](const PlacedLight& l, const Vec3& centre) {
                auto [it, fresh] = seen.try_emplace(&l);
                if (fresh) {
                    const auto far = l.kind == PlacedLight::Kind::Directional
                        ? Vec3{centre.x-l.direction.x*1e5f, centre.y-l.direction.y*1e5f, centre.z-l.direction.z*1e5f} : l.origin;
                    it->second = std::none_of(sources.begin(), sources.end(),
                                              [&](const auto* src) { return src->blocked(centre, far); });
                }
                return it->second;
            };
            return mover_light(lights, actor, at, normal, clear);
        };
    }

    // The light of the side that the lamps reach. A cook of one map does not know all its lamps yet.
    float typical_light(const Mover& m, const std::vector<Vec3>& at, const std::vector<Vec3>& normals) const {
        if (!chapter) return .5f;
        size_t met = 0;
        const auto shine = mover_lights(m, met);
        float sum = 0, squares = 0;
        for (size_t i = 0; i < at.size(); ++i) {
            const auto c = shine(at[i], normals[i]);
            const float light = (c[0] + c[1] + c[2]) / 3;
            sum += light;
            squares += light * light;
        }
        return sum > 0 ? std::clamp(squares / sum, .1f, 4.f) : .5f;
    }

    // Light the moving meshes. A wall between the light and the middle of the actor hides it.
    void light_movers() {
        if (movers.empty()) return;
        if (!chapter) {
            for (size_t i = 0; i < scene.draws.size(); ++i) {
                const auto& d = scene.draws[i];
                const auto flags = scene.materials.at(d.material_index).flags;
                if (moving_draws.count(i) || flags & (vita::kMaterialMasked | vita::kMaterialTranslucent |
                                                      vita::kMaterialAdditive | vita::kMaterialModulate)) continue;
                local.add(d.index_count, [&](size_t i) {
                    const auto& v = scene.vertices[d.first_vertex + scene.indices[d.first_index + i]];
                    return Vec3{v.x, v.y, v.z};
                });
            }
        }
        std::ofstream report;
        report.exceptions(std::ios::failbit | std::ios::badbit);
        report.open(dst / "movers.tsv");
        std::ofstream inventory(dst / "lights.tsv");
        inventory << "light\tclass\tx\ty\tz\tradius\tfalloff\tchannels\tcomposite\tshadows"
                     "\tred\tgreen\tblue\n";
        if (chapter) {
            for (const auto& entry : chapter->maps) inventory << entry.second.placed_lights.str();
        } else inventory << local.placed_lights.str();
        report << "level\tcomponent\tx\ty\tz\tenvironment\tchannels\tlights\tred\tgreen\tblue\n";
        for (const auto& m : movers) {
            size_t met = 0;
            const auto shine = mover_lights(m, met);
            Light3 most{};
            for (size_t i = 0; i < m.normals.size(); ++i) {
                auto& v = scene.vertices.at(m.first_vertex + i);
                const auto light = shine({v.x, v.y, v.z}, m.normals[i]);
                add_vertex_light(v, light);
                for (int k = 0; k < 3; ++k) most[k] = std::max(most[k], light[k]);
            }
            report << m.level << '\t' << m.path << '\t' << m.actor.centre.x << '\t' << m.actor.centre.y << '\t'
                   << m.actor.centre.z << '\t' << m.actor.environment + m.actor.mean << '\t' << m.actor.channels << '\t' << met
                   << '\t' << most[0] << '\t' << most[1] << '\t' << most[2] << '\n';
        }
    }

    // Measure the free room around each vertex of a beam. Doors and lifts do not count: they move.
    // A beam that moves with its lift meets only the walls of that lift. Any other beam meets the walls of
    // all the levels that can be there with its own, in one order: zones share the bytes of a level.
    void fill_beam_rooms() {
        std::map<std::pair<int, std::string>, std::vector<size_t>> groups;
        for (const auto i : beam_draws) groups[{scene.draws[i].binding_index, draw_levels.at(i)}].push_back(i);
        for (const auto& [group, draws] : groups) {
            const auto& [binding, level] = group;
            beam::V3 lo{INFINITY,INFINITY,INFINITY}, hi{-INFINITY,-INFINITY,-INFINITY};
            const auto at = [&](size_t v) { const auto& p = scene.vertices[v]; return beam::V3{p.x, p.y, p.z}; };
            for (const auto i : draws)
                for (uint32_t v = 0; v < scene.draws[i].vertex_count; ++v) {
                    const auto p = at(scene.draws[i].first_vertex + v);
                    for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
                }
            beam::Rooms rooms(lo, hi);
            if (chapter && binding < 0) {
                for (const auto& name : chapter->neighbours.at(level))
                    chapter->maps.at(name).triangles([&](const Vec3& a, const Vec3& b, const Vec3& c, bool two_sided) {
                        rooms.add({a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z}, two_sided);
                    });
            } else for (size_t i = 0; i < scene.draws.size(); ++i) {
                const auto& d = scene.draws[i];
                const auto flags = scene.materials.at(d.material_index).flags;
                if (d.binding_index != binding || (binding < 0 && moving_draws.count(i)) ||
                    flags & (vita::kMaterialMasked | vita::kMaterialTranslucent | vita::kMaterialAdditive |
                             vita::kMaterialModulate)) continue;
                for (uint32_t j = 0; j < d.index_count; j += 3) {
                    const auto corner = [&](int k) { return at(d.first_vertex + scene.indices[d.first_index + j + k]); };
                    rooms.add(corner(0), corner(1), corner(2), flags & vita::kMaterialTwoSided);
                }
            }
            // A beam has no soft end at a wall: say how many meet one before their far end, and the most that is lost.
            size_t cut = 0, behind = 0, beside = 0;
            float kept = 1;
            for (const auto i : draws) {
                const auto d = scene.draws[i];  // a copy: the rest of a beam adds a draw
                const auto packed_end = [&](size_t v) { return reinterpret_cast<uint8_t*>(&scene.vertices[d.first_vertex + v]) + 12; };
                // v runs from the lamp to the far end.
                beam::V3 ends[2]{}, middle{};
                float weight[2]{};
                for (uint32_t v = 0; v < d.vertex_count; ++v) {
                    const auto p = at(d.first_vertex + v);
                    const float far = beam::unpack(packed_end(v)).v;
                    for (int k = 0; k < 3; ++k) middle[k] += p[k] / d.vertex_count;
                    if (far > .02f && far < .98f) continue;
                    ++weight[far > .5f];
                    for (int k = 0; k < 3; ++k) ends[far > .5f][k] += p[k];
                }
                for (int e = 0; e < 2; ++e) for (int k = 0; k < 3; ++k) ends[e][k] = weight[e] ? ends[e][k] / weight[e] : middle[k];
                // A lamp hangs in the room of its cone. A shaft comes from outside, through a window: the room it
                // lights is around its middle.
                const bool lamp = beam::unpack(scene.materials.at(d.material_index).flags).kind == beam::Kind::Cone;
                const auto inside = lamp ? rooms.entry(ends[0], ends[1]) : middle;
                const float part = rooms.free_part(inside, ends[1]);
                cut += part < .98f;
                kept = std::min(kept, part);
                for (uint32_t v = 0; v < d.vertex_count; ++v) {
                    const size_t id = d.first_vertex + v;
                    auto* bytes = packed_end(v);
                    auto corner = beam::unpack(bytes);
                    corner.room = rooms.around(at(id), inside);
                    const auto packed = beam::pack(corner);
                    // The frame stays as it is: only the six distances are new.
                    std::copy_n(packed.begin() + 2, 2, bytes + 2);
                    std::copy_n(packed.begin() + 8, 4, bytes + 8);
                }
                if (!beams_behind || !lamp || part >= .98f) continue;
                switch (beam_behind(i, rooms, inside, ends[1])) {
                case 1: ++behind; break;
                case 2: ++beside; break;
                }
            }
            std::cout << "beam rooms: level=" << level << " binding=" << binding << " draws=" << draws.size() << " walls=" << rooms.walls()
                      << " cut_by_wall=" << cut << " least_kept=" << kept << " behind=" << behind << " beside=" << beside << '\n';
        }
    }

    // The PC draws the whole mesh of a cone, so its light goes on in the room behind the wall. The room of a corner is
    // measured from one side of the wall only: the rest is a draw of its own, cut off at the wall, with the room behind.
    // 0: nothing is left there. 2: the cone also passes beside the wall, and that light would count twice.
    int beam_behind(size_t draw, const beam::Rooms& rooms, const beam::V3& inside, const beam::V3& end) {
        const auto place = rooms.behind(inside, end);
        if (!place) return 0;
        auto d = scene.draws[draw];
        beam::Piece mesh;
        for (uint32_t v = 0; v < d.vertex_count; ++v) {
            const auto& from = scene.vertices[d.first_vertex + v];
            mesh.at.push_back({from.x, from.y, from.z});
            mesh.corner.push_back(beam::unpack(reinterpret_cast<const uint8_t*>(&from) + 12));
        }
        mesh.index.assign(scene.indices.begin() + d.first_index, scene.indices.begin() + d.first_index + d.index_count);
        const auto piece = beam::piece_behind(mesh, place->wall, place->towards);
        if (piece.index.empty()) return 0;
        if (piece.at.size() > 65535) throw std::runtime_error("section exceeds local index limit");
        for (const auto& p : piece.at) {
            const beam::V3 past{place->wall[0] - p[0], place->wall[1] - p[1], place->wall[2] - p[2]};
            const float size = std::sqrt(beam::dot(place->towards, place->towards));
            if (beam::dot(place->towards, past) > 5 * size && rooms.sees(inside, p)) return 2;
        }
        d.first_vertex = uint32_t(scene.vertices.size());
        d.vertex_count = uint32_t(piece.at.size());
        d.first_index = uint32_t(scene.indices.size());
        d.index_count = uint32_t(piece.index.size());
        for (size_t v = 0; v < piece.at.size(); ++v) {
            auto corner = piece.corner[v];
            corner.room = rooms.around(piece.at[v], place->inside);
            vita::SceneVertex to;
            to.x = piece.at[v][0]; to.y = piece.at[v][1]; to.z = piece.at[v][2];
            const auto packed = beam::pack(corner);
            std::memcpy(reinterpret_cast<uint8_t*>(&to) + 12, packed.data(), packed.size());
            scene.vertices.push_back(to);
        }
        for (const auto i : piece.index) scene.indices.push_back(i);
        if (const auto row = beam_reach.find(draw); row != beam_reach.end()) reach_rows << scene.draws.size() << row->second;
        if (moving_draws.count(draw)) moving_draws.insert(scene.draws.size());
        draw_levels.push_back(std::string(draw_levels[draw]));
        scene.draws.push_back(d);
        return 1;
    }

    void prepare_planes(const MeLightMap& light) {
        std::string why;
        for (int i = 0; i < 3; ++i) {
            auto* plane = light.planes[i];
            if (!planes.insert(plane).second) continue;
            // Zones of a chapter cook at the same time and share the planes. A rename never
            // shows another process half a file.
#ifdef _WIN32
            const int id = _getpid();
#else
            const int id = getpid();
#endif
            const auto path = assets / asset_name(plane);
            auto part = path;
            part += "." + std::to_string(id);
            if (!write_vita_texture(source(plane, 0), part.string(), &why)) throw std::runtime_error(why);
            fs::rename(part, path);
        }
    }

    void collect(Object* obj) {
        if (!obj || !obj->cls || !obj->package || obj->export_index < 0) return;
        const auto kind = obj->cls->name;
        if (kind == names().make("StaticMeshComponent") && me_placed_actor(obj->outer) &&
            !(obj->flags & RF_ArchetypeObject)) component(obj);
        if (auto* inherited = me_inherited_mesh(obj)) component(inherited);
        if (!gathering) collect_bodies(obj), collect_piece(obj);
        if (!chapter && me_placed_actor(obj) && apt::is_a(obj, "Light")) place_light(obj);
        if (me_placed_actor(obj) && apt::is_a(obj, "SkeletalMeshActor")) hanging(obj);
        if (kind == names().make("Model") && obj->outer && obj->outer->cls &&
            obj->outer->cls->name == names().make("Level")) {
            BspMesh bsp;
            std::string why;
            if (!load_bsp(lk, obj, &bsp, &why)) throw std::runtime_error(obj->path() + ": " + why);
            if (gathering) {
                for (const auto& d : bsp.draws)
                    caster(diffuse::surface_material(lk,d.material), bsp.vertices, bsp.indices, d.first_index, d.index_count, nullptr);
                return;
            }
            BspLighting lighting(lk, obj, bsp, [&](const MeLightMap& light) { prepare_planes(light); });
            // BSP bindings are verified against the package's original slots, including null ones.
            for (auto& d : bsp.draws) d.material = diffuse::surface_material(lk,d.material);
            // No light reached these faces when the level was built. The PC draws them black.
            const auto dark = black_light(bsp.vertices.size());
            const auto face_light = [&](const BspDraw& d) {
                const auto* light = &lighting.lights.at(d.node);
                return light->type == MeLightMap::Type::None && takes_light(d.material) ? &dark : light;
            };
            for (const auto& d : bsp.draws) {
                const auto* light = face_light(d);
                emit(obj->package->name(), bsp.vertices, bsp.indices, d.first_index, d.index_count,
                     d.material, nullptr, light, 1);
                auto& draw = scene.draws.back();
                if (light->type == MeLightMap::Type::Atlas && !glowing_slots.count(draw.material_index))
                    draw.lightmap_index = lighting.binding(pages, scene, d.node, emission.at(draw.material_index));
                decals.project(lighting.receivers.at(d.node), bsp.vertices, bsp.indices, d.first_index, d.index_count,
                               nullptr, draw.lightmap_index);
            }
            ++models;
            bsp_faces += int(bsp.triangles);
        }
        if (obj == start) {
            const auto pos = value<Vec3>(obj, "Location", PropKind::Struct);
            const auto rot = value<Rot3>(obj, "Rotation", PropKind::Struct);
            views << pos.x << ' ' << pos.y << ' ' << pos.z << ' ' << int16_t(rot.yaw) * (360. / 65536)
                  << ' ' << int16_t(rot.pitch) * (360. / 65536) << " 90\n";
            ++num_views;
        }
    }

    // Levels that arrive after the zone is drawn. All that stands still in one has one binding, to show with it.
    std::vector<std::string> late;

    void bind_late_levels() {
        for (const auto& name : late) {
            const auto& packages = lk.packages();
            const auto package = std::find_if(packages.begin(), packages.end(), [&](const auto& p) { return p->name() == name; });
            // The runtime asks for the level by this name. Another spelling would never show it.
            if (package == packages.end()) throw std::runtime_error("late level " + name + " is no package of this scene");
            size_t placed = 0;
            for (auto* o : lk.package_exports(size_t(package - packages.begin())))
                placed += o && o->cls && names().str(o->cls->name) == "StaticMeshActor" && !(o->flags & RF_ArchetypeObject);
            const auto index = int32_t(scene.bindings.size());
            size_t draws = 0;
            for (size_t i = 0; i < scene.draws.size(); ++i)
                if (draw_levels[i] == name && scene.draws[i].binding_index < 0) {
                    scene.draws[i].binding_index = index;
                    scene.draws[i].flags |= vita::kSceneStandsStill;
                    ++draws;
                }
            std::cout << "late level " << name << " draws=" << draws << " placed=" << placed << '\n';
            SceneBinding binding;
            binding.actor = SceneBinding::whole_level;
            binding.component = binding.level = name;
            for (int k = 0; k < 4; ++k) binding.baked_actor[5 * k] = 1.f;
            scene.bindings.push_back(std::move(binding));
        }
    }

    void finish(size_t map_count) {
        survey.run(stem, "scene", "strip doors", [&] { emit_strip_doors(); });
        emit_wire_meshes();
        decals.rest();
        if (draw_levels.size() != scene.draws.size()) throw std::runtime_error("a draw without its level");
        bind_late_levels();
        views.close(); provenance.close();
        std::cout << "graph_bakes=" << baked << " emissive=" << glowing << " translucent_BC3=" << coverage
                  << " scalar_opacity=" << scalar_alpha << " looks=" << looks << " worn=" << worn_draws << " tinted=" << tinted << " beams=" << beam_materials << " added_light=" << added_light << " diagnostics=" << diagnostics << '\n';
        if (campaign) {
            mutable_draws.close();
            std::ofstream inventory;
            inventory.exceptions(std::ios::failbit | std::ios::badbit);
            inventory.open(dst / "assets.tsv");
            inventory << "kind\tpackage\texport\tpath\n";
            for (auto* obj : lk.objects()) {
                if (!meshes.count(obj) && !ads.count(obj)) continue;
                inventory << (meshes.count(obj) ? "mesh" : "ad") << '\t' << obj->package->name()
                          << '\t' << obj->export_index + 1 << '\t' << obj->path() << '\n';
            }
            inventory.close();
            std::cout << "decoded_meshes=" << meshes.size() << " ads=" << ads.size() << '\n';
        }
        std::printf("placements=%d absent=%d hidden=%d overrides=%d atlas=%d vertex=%d BSP=%d/%d views=%d\n",
                    placed, absent, hidden, overrides, atlas_lit, vertex_lit, models, bsp_faces, num_views);
        std::printf("strip_doors=%d own_lighting_channels=%zu unset=%zu\n", strip_doors, own_channels, unset_channels);
        const char* label = campaign ? stem.c_str() : "Edge";
        std::printf("%s bindings=%zu material_lists=%d\n", label, scene.bindings.size(), override_lists);
        std::printf("%s slots=%d non_null=%d LOI actors=%d draws=%d\n",
                    label, override_slots, non_null_slots, loi_actors, loi_draws);
        // Every map has one BSP model, and the checkpoint one view.
        if (size_t(models) != map_count || num_views != 1)
            throw std::runtime_error("incomplete scene graph: " + stem + " models=" + std::to_string(models) + "/" +
                                     std::to_string(map_count) + " views=" + std::to_string(num_views));
        // Most zones have all of these. The end of Subway_p has no runner vision object, so a
        // missing kind is not an error by itself. The chapters written in C++ have them all.
        std::string without;
        const std::pair<const char*, bool> kinds[] = {
            {"light map atlas", atlas_lit}, {"vertex light", vertex_lit}, {"material override", overrides},
            {"moving mesh", !scene.bindings.empty()}, {"masked material", scene.masked_draws()},
            {"runner vision", loi_draws}};
        for (const auto& [name, present] : kinds)
            if (!present) without += (without.empty() ? "" : ", ") + std::string(name);
        if (!without.empty()) {
            std::cout << "scene without " << without << '\n';
            if (survey) survey.add(stem, "content", stem, "scene without " + without);
            else if (stem == "Edge_p" || stem == "Edge_Pt2" || stem == "Escape_p" || stem == "Stormdrain_p")
                throw std::runtime_error("incomplete scene graph: " + stem + " without " + without);
        }
        light_movers();
        fill_beam_rooms();
        if (pattern_size) write_patterns();
        // One row for each draw of the scene, so only now: a fence joins several panels, and a beam goes on behind a wall.
        if (draw_levels.size() != scene.draws.size()) throw std::runtime_error("a draw without its level");
        for (size_t i = 0; i < draw_levels.size(); ++i)
            levels << scene.draws[i].first_index << ',' << scene.draws[i].index_count << ',' << draw_levels[i] << '\n';
        levels.close(); reach_rows.close();
        // Attach after mesh bindings so an adjacent lit section cannot
        // overwrite the ramp. All the gradients in the scene share it.
        int ramp = -1;
        if (!vertex_emission.empty()) for (auto& draw : scene.draws) if (vertex_emission.count(draw.material_index)) {
            if (ramp < 0) ramp = pages.append_blue_ramp(scene);
            draw.lightmap_index = ramp;
        }
        pages.bake(scene, dst);
        for (const auto& [slot,layer] : emitting) {
            for (auto& draw : scene.draws) if (draw.material_index==slot) {
                for (size_t j=draw.first_vertex;j<draw.first_vertex+draw.vertex_count;++j) {
                    auto& v=scene.vertices.at(j);
                    uint16_t rgb[3];
                    std::memcpy(rgb,&v.nx,sizeof rgb);
                    const auto channel=[&](int k) { return uint8_t(std::clamp(half_to_float(rgb[k]),0.f,1.f)*255+.5f); };
                    v.nx=channel(0); v.ny=channel(1); v.nz=channel(2); v.reserved=255;
                    const auto& xy=emission_uv.at(j);
                    v.u2=xy[0]; v.v2=xy[1];
                }
            }
        }
        const auto& texture_dir = catalog.empty() ? dst : catalog;
        if (!catalog.empty()) intern_textures(dst, scene.textures, catalog);
        if (campaign) {
            std::ofstream meta;
            meta.exceptions(std::ios::failbit | std::ios::badbit);
            meta.open(dst / "scene.meta");
            meta << "texture_dir=" << texture_dir.lexically_relative(dst).generic_string() << '\n';
            meta.close();
        }
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            const auto& mat = scene.materials[i];
            manifest << mat.name << '\t' << mat.flags << '\t'
                     << (mat.texture_index < 0 ? "-" : scene.textures.at(mat.texture_index)) << '\t'
                     << rules.at(i) << '\n';
        }
        manifest.close();
        const auto path = dst / (stem + ".vsc");
        write_scene(path, scene);
        vita::SceneData reread, mapped;
        std::string error;
        if (!vita::load_scene_file(path.string(), &reread, &error) ||
            !vita::batch_irradiance_scene(reread, &mapped, &error))
            throw std::runtime_error("scene validation: " + error);
        if (scene.triangle_count() != mapped.triangle_count() || scene.indices != reread.indices ||
            scene.textures != reread.textures)
            throw std::runtime_error("draw topology lost in roundtrip");
        if (scene.bindings.size() != reread.bindings.size() || scene.draws.size() != reread.draws.size())
            throw std::runtime_error("draw or binding count changed in roundtrip");
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            const auto& a = scene.materials[i];
            const auto& b = reread.materials.at(i);
            if (vita::surface_name(a.name,a.surface) != vita::surface_name(b.name,b.surface) || a.runner_actor != b.runner_actor ||
                a.flags != b.flags || a.texture_index != b.texture_index ||
                std::memcmp(a.loi_color, b.loi_color, sizeof a.loi_color))
                throw std::runtime_error("changed material: " + a.name);
        }
        for (size_t i = 0; i < scene.bindings.size(); ++i) {
            const auto& a = scene.bindings[i];
            const auto& b = reread.bindings[i];
            if (a.actor != b.actor || a.component != b.component || a.level != b.level ||
                std::memcmp(a.baked_actor, b.baked_actor, sizeof a.baked_actor))
                throw std::runtime_error("changed binding: " + a.actor);
        }
        for (size_t i = 0; i < scene.draws.size(); ++i) {
            const auto& a = scene.draws[i];
            const auto& b = reread.draws[i];
            if (a.material_index != b.material_index || a.binding_index != b.binding_index ||
                a.lightmap_index != b.lightmap_index || a.flags != b.flags ||
                a.first_index != b.first_index || a.index_count != b.index_count ||
                a.first_vertex != b.first_vertex || a.vertex_count != b.vertex_count)
                throw std::runtime_error("changed draw: " + std::to_string(i));
        }
        // The shared catalog has now replaced local image names by the names in the VSC.
        // An ordinary recook in a reused stage must not opt in via a stale table.
        fs::remove(dst / "mirrors.tsv");
        fs::remove(dst / "mirror.frames");
        if (mirror_rows && !reflection_rows.empty()) {
            std::ofstream table(dst / "mirrors.tsv");
            table << "material\ttexture\tcube\tsky\tmoves\tleft\tat\tby\tmean\topacity\n";
            for (const auto& [slot,row] : reflection_rows) {
                const auto& m = scene.materials.at(slot);
                table << m.name << '\t' << (m.texture_index < 0 ? "-" : scene.textures.at(m.texture_index)) << '\t' << row << '\n';
            }
            if (!table) throw std::runtime_error("cannot write mirrors.tsv");
            frames.resize(scene.vertices.size());
            std::ofstream out(dst / "mirror.frames", std::ios::binary);
            if (!out.write(reinterpret_cast<const char*>(frames.data()), std::streamsize(frames.size()*sizeof(frames[0]))))
                throw std::runtime_error("cannot write reflection frames");
        }
        size_t arena = 0, bytes = 0;
        for (const auto& name : reread.textures)
            bytes += vita_check((texture_dir / name).string(), arena);
        const auto block = [](size_t n) { return (n + 262143) / 262144 * 262144; };
        const auto vb = 24 * scene.vertices.size(), ib = 2 * scene.indices.size();
        const auto gpu = block(vb) + block(ib) + block(arena + 16);
        const auto gpu_user_vb = block(ib) + block(arena + 16);
        std::cout << "VSC_bytes=" << fs::file_size(path) << " VTX_bytes=" << bytes
                  << " geometry=" << vb + ib << " static_CDRAM=" << gpu
                  << " tex_ib_CDRAM=" << gpu_user_vb
                  << " max_diffuse=" << max_diffuse << " max_backdrop=" << max_backdrop
                  << " dedup=" << texture_dedups << '\n';
        // With every pattern apart the scene is only measured: no console gets it.
        const bool measured = (pattern_size && chosen.empty()) || no_budget;
        // The level pack puts vertices in user memory. Its final bank check includes
        // all the levels that can be resident together, with their lights and LODs.
        if (streamed) {
            if (!measured && gpu_user_vb > 80u * 1024 * 1024)
                throw std::runtime_error("streamed zone texture+index CDRAM exceeds 80 MiB");
        } else if (!measured && max_diffuse == 128 && gpu > 85u * 1024 * 1024)
            throw std::runtime_error("static scene exceeds 85 MiB CDRAM budget: " + std::to_string(gpu >> 20) + " MiB");
        if (!measured && max_diffuse > 128 && gpu_user_vb > 85u * 1024 * 1024)
            throw std::runtime_error("HD texture+index CDRAM exceeds 85 MiB budget");
        std::printf("VSC1 vertices=%zu triangles=%zu draws=%zu textured=%zu batches=%zu materials=%zu "
                    "masked=%zu translucent=%zu additive=%zu two_sided=%zu VTX1=%zu arena=%zu\n",
                    scene.vertices.size(), scene.triangle_count(), scene.draws.size(), scene.textured_draws(),
                    mapped.draws.size(), scene.materials.size(), scene.masked_draws(), scene.translucent_draws(),
                    scene.additive_draws(), scene.two_sided_draws(), scene.textures.size(), arena);
    }

    static size_t vita_check(const std::string& path, size_t& arena) {
        VitaTextureChain chain;
        TextureData image;
        std::string why;
        if (!scan_vita_texture_chain(path, &chain, &why) || !read_vita_texture(path, &image, &why))
            throw std::runtime_error(path + ": " + why);
        if (chain.levels.empty() || chain.levels.size() != image.mips.size() ||
            chain.format != uint8_t(image.format) || chain.file_bytes != fs::file_size(path))
            throw std::runtime_error(path + ": VTX1 chain mismatch");
        for (size_t i = 0; i < image.mips.size(); ++i) {
            const auto& level = chain.levels[i];
            const auto& mip = image.mips[i];
            if (level.width != mip.width || level.height != mip.height || level.bytes != mip.data.size())
                throw std::runtime_error(path + ": VTX1 payload mismatch");
        }
        arena += vita_texture_scene_arena_bytes(chain, true);
        return chain.file_bytes;
    }
};
}  // namespace amr::me::story_cook

namespace {
using namespace amr;
using sp01::Levels;
using me::story_cook::survey;

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

Levels split_list(const std::string& list) {
    Levels result;
    for (size_t pos = 0;;) {
        const auto end = list.find(',', pos);
        result.push_back(list.substr(pos, end - pos));
        require(!result.back().empty(), "empty list entry: " + list);
        if (end == std::string::npos) return result;
        pos = end + 1;
    }
}

struct CookSet {
    unsigned zone;
    std::string checkpoint;  // Empty for a zone-only restore.
};

std::vector<CookSet> selected_sets(const campaign::ChapterSpec& spec, const std::string& list) {
    std::vector<CookSet> result;
    std::set<unsigned> seen;
    for (const auto& token : split_list(list.empty() ? spec.default_checkpoint : list)) {
        const auto* cp = spec.checkpoint(token);
        unsigned zone = cp ? cp->zone : unsigned(spec.provider_count());
        if (!cp) {
            const auto key = NameTable::lower(token);
            for (unsigned i = 0; i < spec.provider_count(); ++i)
                if (key == NameTable::lower(spec.provider_dir(i))) zone = i;
            for (const auto& entry : spec.checkpoints) {
                if (entry.zone == zone) { cp = &entry; break; }
            }
        }
        require(zone < spec.provider_count() && seen.insert(zone).second, "unknown or duplicate set: " + token);
        result.push_back({zone, cp ? cp->name : ""});
    }
    return result;
}

void write_boot_pack(const fs::path& plain, const Levels& packages, const std::string& id) {
    uint64_t bytes = 0;
    for (const auto& name : packages) {
        const auto file = (plain / (name + ".upk")).string();
        BodyCookInfo info;
        std::string why;
        if (!body_cook_package(file, id, "", body_blob_path(file), true, &info, &why))
            throw std::runtime_error(name + ": " + why);
        bytes += info.file_bytes;
    }
    std::ofstream stamp(plain / "me-boot.id", std::ios::binary);
    stamp << id << '\n';
    stamp.close();
    require(bool(stamp), "cannot publish boot stamp");
    std::cout << "AMB1=" << packages.size() << " bytes=" << bytes << " id=" << id << '\n';
}

// Each AMB1 binds to the ordered boot digest. Share only immutable UPKs,
// never a blob or a stamp between different checkpoint worlds.
using StagedPackages = std::map<std::string, fs::path>;
fs::path stage_set(const fs::path& data, const fs::path& input, const fs::path& dir,
                   const Levels& levels, const Levels& packages, bool boot, StagedPackages& staged) {
    const auto plain = dir / "plain";
    const auto stamp = plain / "me-boot.id";
    fs::create_directories(dir);
    if (boot) fs::create_directories(plain);
    if (boot || fs::exists(stamp)) {
        Sha256 pack;
        for (const auto& name : packages) {
            const auto file = name + ".upk";
            auto src = input / "plain" / file;
            if (!fs::exists(src) && std::find(levels.begin(), levels.end(), name) == levels.end())
                src = data / "plain" / file;
            const auto dst = plain / file;
            if (boot && !fs::exists(dst)) {
                // Never link to the input tree. Other cooks may be checking
                // its file version (including ctime) at the same time.
                const auto prior = staged.find(name);
                std::error_code ec;
                if (prior != staged.end()) fs::create_hard_link(prior->second, dst, ec);
                if (prior == staged.end() || ec) fs::copy_file(src, dst);
            }
            Sha256Digest a, b;
            uint64_t n, m;
            require(sha256_file(src.string(), &n, &a) && sha256_file(dst.string(), &m, &b) &&
                    n == m && a == b, "missing or stale staged package: " + name);
            pack.update(a.data(), a.size());
            staged.emplace(name, dst);
        }
        const auto id = sha256_hex(pack.digest());
        if (fs::exists(stamp)) {
            std::string prior;
            require(std::getline(std::ifstream(stamp), prior) && prior == id, "stale boot stamp: " + dir.string());
        }
        if (boot) write_boot_pack(plain, packages, id);
    }
    std::ofstream out(dir / "zone.levels");
    for (const auto& level : levels) out << level << '\n';
    out.close();
    std::ifstream check(dir / "zone.levels");
    Levels reread;
    for (std::string value; std::getline(check, value);) reread.push_back(value);
    require(out && check.eof() && reread == levels, "set manifest mismatch");
    return fs::exists(stamp) ? plain : input / "plain";
}

void stage_packages(const fs::path& data, const fs::path& input, const fs::path& stage, const Levels& first, const Levels& last) {
    const auto plain = stage / "plain";
    fs::create_directories(plain);
    auto copy = [&](const fs::path& src) {
        const auto dst = plain / src.filename();
        if (!fs::exists(dst)) fs::copy_file(src, dst);
        uint64_t n = 0, m = 0;
        Sha256Digest a, b;
        require(sha256_file(src.string(), &n, &a) && sha256_file(dst.string(), &m, &b) &&
                n == m && a == b, "staged package differs, use a new output: " + src.string());
        return a;
    };
    Sha256 pack;
    const auto all = sp01::packages(first);
    for (const auto& name : all) {
        fs::path src = input / "plain" / (name + ".upk");
        if (!fs::exists(src) && (name == "TdSharedContent" || name == "TdSpContent"))
            src = data / "plain" / (name + ".upk");
        const auto hash = copy(src);
        pack.update(hash.data(), hash.size());
    }
    for (const auto& name : last)
        if (std::find(first.begin(), first.end(), name) == first.end())
            copy(input / "stream" / (name + ".upk"));
    for (const char* file : {"zone0.levels", "zone2.levels"})
        fs::copy_file(input / file, stage / file, fs::copy_options::overwrite_existing);
    write_boot_pack(plain, all, sha256_hex(pack.digest()));
}

void collisions(Linker& lk, const Levels& levels, const fs::path& dir, bool samples = false) {
    fs::create_directories(dir);
    LevelCollisionSourceHashes hashes;
    std::set<std::string> sources;
    uint64_t bytes = 0, resident = 0;
    size_t blockers = 0, instances = 0, triggers = 0, trigger_tris = 0;
    for (const auto& level : levels) survey.run(level, "collision", level, [&] {
        std::string why;
        LevelCollisionIdentity id;
        if (!level_collision_identity(lk, level, "", &id, &why, &hashes, 3))
            throw std::runtime_error(level + ": " + why);
        sources.insert(id.sources.begin(), id.sources.end());
        auto verify = [&](const std::string& file, const CollisionGeometry& original) {
            CollisionGeometry check;
            uint64_t stored = 0, computed = 0;
            bool enclosed = false;
            if (!check.load_level_cooked(file, lk, id.key, id.sources, &why, 3) ||
                !check.instanced_corner_hash(stored, computed, enclosed, &why) || !enclosed ||
                stored != computed || !original.same_triangles(check, &why))
                throw std::runtime_error(file + ": ALC3 roundtrip: " + why);
            bytes += fs::file_size(file);
            resident += check.stats().bytes;
        };
        CollisionGeometry scene, brushes;
        const auto file = (dir / (level + ".alc")).string();
        if (!scene.cook_level_instanced(file, lk, level, id.key, id.sources, &why) ||
            scene.stats().bad_exports || scene.stats().missing_meshes)
            throw std::runtime_error(level + ": incomplete collision " + why + " bad_exports=" +
                                     std::to_string(scene.stats().bad_exports) + " missing_meshes=" +
                                     std::to_string(scene.stats().missing_meshes));
        verify(file, scene);
        blockers += scene.stats().brush_models;
        instances += scene.stats().mesh_instances;
        if (!brushes.build_me_volumes(lk, level, &why)) throw std::runtime_error(why);
        if (!brushes.triangle_count()) return;
        me_volume_key(id.key);
        const auto volumes = (dir / (level + ".volumes.alc")).string();
        if (!brushes.save_level_instanced(volumes, lk, id.key, id.sources, &why))
            throw std::runtime_error(level + ": " + why);
        verify(volumes, brushes);
        triggers += brushes.stats().brush_models;
        trigger_tris += brushes.triangle_count();
        if (survey) survey.add(level, "volumes", level, std::to_string(brushes.triangle_count()) + " triangles");
    });
    if (samples) {
        const auto index = dir.parent_path() / "alc3.sources";
        const auto tmp = index.string() + ".tmp";
        // The row signatures already bind this revision. Print it too,
        // so an obsolete stage can name its cooker without a package read.
        std::ofstream(tmp, std::ios::binary) << "@" << body_blob_revision() << "\n";
        for (const auto& pkg : lk.packages()) {
            if (!sources.count(pkg->name())) continue;
            LevelCollisionIdentity::Cost cost;
            uint64_t size;
            Sha256Digest digest;
            require(hashes.hash(pkg->source_path(), &size, &digest, cost, false) && cost.package_hits &&
                    hashes.append_sample(tmp, pkg->source_path(), digest), "changed source: " + pkg->name());
        }
        LevelCollisionSourceHashes check;
        require(check.open_samples(tmp), "invalid alc3.sources");
        for (const auto& level : levels) {
            LevelCollisionIdentity id;
            std::string why;
            require(level_collision_identity(lk, level, "", &id, &why, &check, 3) &&
                    id.cost.sample_hits == id.sources.size(), level + ": incomplete alc3.sources " + why);
        }
        fs::rename(tmp, index);
        std::cout << "alc3.sources=" << sources.size() << " verified\n";
    }
    std::cout << dir.filename().string() << " ALC3=" << levels.size() << " bytes=" << bytes
              << " resident=" << resident << " instances=" << instances << " blockers=" << blockers
              << " triggers=" << triggers << " trigger_tris=" << trigger_tris << '\n';
}

// Run the same topology-preserving LOD writer and self-check as the renderer
// tools. No shell interpretation of user-provided directories.
void lod(const fs::path& bin, const fs::path& scene, const std::string& stem) {
    std::string tool = (bin / "amr_scene_lod_build").string();
    std::string file = (scene / (stem + ".vsc")).string(), csv = (scene / "source-map.csv").string();
    std::string output = file + ".vsl";
#ifdef _WIN32
    tool += ".exe";
    const auto quote = [](const std::string& path) { return "\"" + path + "\""; };
    require(_spawnl(_P_WAIT, tool.c_str(), quote(tool).c_str(), quote(file).c_str(),
                    quote(csv).c_str(), quote(output).c_str(), nullptr) == 0, "LOD cook failed");
#else
    char* args[]{tool.data(), file.data(), csv.data(), output.data(), nullptr};
    pid_t pid;
    require(posix_spawn(&pid, tool.c_str(), nullptr, nullptr, args, environ) == 0, "cannot launch " + tool);
    int status;
    pid_t done;
    do { done = waitpid(pid, &status, 0); } while (done < 0 && errno == EINTR);
    require(done == pid && WIFEXITED(status) && !WEXITSTATUS(status), "LOD cook failed");
#endif
}

// The live sets that need a scene of their own.
std::vector<size_t> live_scenes(const campaign::ChapterSpec& spec, const fs::path& plain) {
    return campaign::live_sets_with_new_pictures(spec, [&](const std::string& level) {
        return !campaign::drawn_class((plain / (level + ".upk")).string()).empty();
    });
}

// Even a single --set invocation must see the same lights and the same walls. Keep
// this linker separate from the zone used for collision, materials and checkpoints.
me::story_cook::ChapterLights chapter_lights(const campaign::ChapterSpec& spec, const fs::path& data,
                                            const fs::path& input, bool late,
                                            const std::vector<size_t>& live) {
    me::story_cook::ChapterLights result;
    // Visit each source map once, in its first authored restore. A union of two
    // restores is not itself a valid world and may contain incompatible scripts.
    std::vector<Levels> sets;
    for (const auto& zone : spec.zones) sets.push_back(late ? campaign::scene_levels(spec, zone) : zone);
    // Keep the neighbours of existing scenes unchanged when a live set adds a new light source.
    const auto scenes = sets;
    for (size_t i : live) sets.push_back(spec.live_sets.at(i));
    for (const auto& levels : sets) {
        if (std::all_of(levels.begin(), levels.end(), [&](const auto& name) { return result.maps.count(name); }))
            continue;
        MeRuntime rt;
        sp01::boot(rt, data.string(), (input / "plain").string(), levels, "INT");
        World world(rt.linker, *rt.vm);
        instance_me_meshes(world);
        std::string why;
        if (!world.adopt_levels(levels, &why)) throw std::runtime_error(why);
        // An art package must have identical looks even after the level
        // containing the sequence that changes them has streamed out.
        me::collect_scalar_writes(rt.linker, result.scalar_writes);
        me::story_cook::Cook cook(rt.linker);
        for (size_t n = 0; n < rt.linker.packages().size(); ++n) {
            const auto& name = rt.linker.packages()[n]->name();
            if (std::find(levels.begin(), levels.end(), name) == levels.end() || result.maps.count(name)) continue;
            // The movers of a checkpoint's levels keep the lights of those; a late level sees all that is there with it.
            auto& neighbours = result.neighbours[name];
            neighbours = me::mover_levels(spec.zones, name);
            if (neighbours.empty()) neighbours = me::mover_levels(scenes, name);
            if (neighbours.empty()) neighbours = me::mover_levels(sets, name);
            cook.gathering = &result.maps[name];
            for (auto* obj : rt.linker.package_exports(n)) cook.collect(obj);
        }
    }
    return result;
}

void cook_scene(MeRuntime& rt, World& w, const fs::path& data, const fs::path& input,
                const fs::path& scene, const Levels& levels, int limit,
                const std::string& checkpoint_name, const std::string& stem,
                bool story = false, const fs::path& catalog = {},
                const me::story_cook::ChapterLights* lights = nullptr, bool backdrop = false, int light_side = 0,
                const Levels& late = {}) {
    auto& lk = rt.linker;
    auto* start = sp01::checkpoint(w, checkpoint_name);
    if (backdrop) {
        // The map behind a menu has no player and no checkpoint: its first camera is the view.
        for (auto* actor : w.actors())
            if (!start && actor && apt::is_a(actor, "CameraActor")) start = actor;
        require(start, "a map behind a menu needs a camera");
    } else if (story && checkpoint_name.empty()) {
        // Live and zone-only providers have no spawn. Use the closest
        // authored checkpoint solely as the view for the LOD writer.
        const auto* spec = campaign::chapter_for_map(levels.front());
        bool matched = std::find(spec->live_sets.begin(), spec->live_sets.end(), levels) != spec->live_sets.end();
        for (auto* obj : lk.objects()) {
            if (obj && obj->package == w.world_info()->package && apt::is_a(obj, "SeqAct_StreamingZone") &&
                sp01::restore_levels(w, obj) == levels) { matched = true; break; }
        }
        require(matched, "no matching streaming zone");
        size_t best = 0;
        for (const auto& cp : spec->checkpoints) {
            const auto& candidates = spec->zones.at(cp.zone);
            const size_t overlap = std::count_if(levels.begin(), levels.end(), [&](const auto& level) {
                return std::find(candidates.begin(), candidates.end(), level) != candidates.end();
            });
            if (overlap > best) { start = sp01::checkpoint(w, cp.name); best = overlap; }
        }
        require(start, "missing streaming zone view");
    } else {
        require(start && sp01::restore_levels(w, start) == levels, checkpoint_name + " manifest mismatch");
    }
    MePost post;
    std::string why;
    if (!read_me_post(lk, levels.front(), post, why)) throw std::runtime_error(why);
    fs::create_directories(scene);
    me::story_cook::Cook cook(lk, input / "light-planes", scene, data / "game/TdGame/CookedPC",
                          limit, start, stem, story, catalog);
    cook.chapter = lights;
    if (lights) cook.settable = me::settable_scalars(lk, lights->scalar_writes);
    cook.mirrors = backdrop;
    cook.sky = apt::property(w.world_info(), "CubeMapOverride").object();
    std::cout << "sky cube " << (cook.sky ? cook.sky->path() : "none") << '\n';
    cook.pages.limit(light_side);
    cook.late = late;
    auto drawn = levels;
    drawn.insert(drawn.end(), late.begin(), late.end());
    for (size_t n = 0; n < lk.packages().size(); ++n) {
        if (std::find(drawn.begin(), drawn.end(), lk.packages()[n]->name()) == drawn.end()) continue;
        for (auto* obj : lk.package_exports(n))
            survey.run(lk.packages()[n]->name(), "decal", obj ? obj->path() : "", [&] { cook.decals.find(obj); });
    }
    for (size_t n = 0; n < lk.packages().size(); ++n) {
        if (std::find(drawn.begin(), drawn.end(), lk.packages()[n]->name()) == drawn.end()) continue;
        for (auto* obj : lk.package_exports(n))
            survey.run(lk.packages()[n]->name(), "scene", obj ? obj->path() : "", [&] { cook.collect(obj); });
    }
    cook.finish(drawn.size());
}

std::vector<uint8_t> read_file(const fs::path& path) {
    const auto size = fs::file_size(path);
    require(size && size <= INT32_MAX, "invalid file size: " + path.string());
    std::vector<uint8_t> data(size);
    std::ifstream in(path, std::ios::binary);
    require(bool(in.read(reinterpret_cast<char*>(data.data()), size)), "cannot read " + path.string());
    return data;
}

std::vector<uint8_t> encode(const Package& pkg, AudioWaveInfo& wave) {
    const auto label = wave.package + ":" + wave.path;
    require(wave.problem.empty() && wave.payload_bytes && wave.payload_bytes <= INT32_MAX &&
            wave.channels >= 1 && wave.channels <= 2 && wave.sample_rate > 0, label + ": " + wave.problem);
    std::vector<uint8_t> bytes(wave.payload_bytes);
    require(pkg.read_range(wave.payload_offset, bytes.data(), bytes.size()), label + ": short payload");
    std::vector<int16_t> pcm;
    if (wave.codec == AudioCodec::OggVorbis) {
        int error = 0;
        std::unique_ptr<stb_vorbis, decltype(&stb_vorbis_close)> stream(
            stb_vorbis_open_memory(bytes.data(), int(bytes.size()), &error, nullptr), stb_vorbis_close);
        require(bool(stream), label + ": Vorbis open failed " + std::to_string(error));
        const auto info = stb_vorbis_get_info(stream.get());
        const auto frames = stb_vorbis_stream_length_in_samples(stream.get());
        require(info.channels == wave.channels && info.sample_rate == unsigned(wave.sample_rate) &&
                frames && frames <= unsigned(INT32_MAX / wave.channels), label + ": Vorbis header");
        pcm.resize(size_t(frames) * wave.channels);
        const int got = stb_vorbis_get_samples_short_interleaved(stream.get(), wave.channels, pcm.data(), int(pcm.size()));
        require(got == int(frames) && !stb_vorbis_get_error(stream.get()), label + ": incomplete decode");
    } else {
        require(wave.codec == AudioCodec::Pcm16 && bytes.size() % (2 * wave.channels) == 0,
                label + ": unsupported PC audio format");
        pcm.resize(bytes.size() / 2);
        for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = int16_t(bytes[2*i] | (bytes[2*i+1] << 8));
    }
    require(!wave.raw_pcm_bytes || 2 * pcm.size() == size_t(wave.raw_pcm_bytes), label + ": PCM size");
    wave.pcm_frames = uint32_t(pcm.size() / wave.channels);
    std::vector<uint8_t> ima;
    require(ima_encode(pcm.data(), wave.pcm_frames, wave.channels, &ima) &&
            ima.size() == ima_encoded_size(wave.pcm_frames, wave.channels), label + ": IMA encoding");
    return ima;
}

void audio(const fs::path& data, const fs::path& input, const fs::path& boot_stage,
           const fs::path& stage, const Levels& levels, const std::string& language) {
    const auto dir = stage / "audio" / language;
    fs::create_directories(dir);
    MeRuntime rt;
    sp01::boot(rt, data.string(), (boot_stage / "plain").string(), levels, language);
    auto& lk = rt.linker;
    World w(lk, *rt.vm);
    Streaming stream(lk, *rt.vm, w);
    const auto localized = [&](const std::string& name) {
        return input / "loc" / (name + "_" + (language == "INT" ? "int" : language) + ".upk");
    };
    stream.set_loader([&](const std::string& name, std::string* why) {
        return Package::load(name, read_file(localized(name)), why);
    });
    Levels sources = levels;
    sources.emplace_back("TdGame");
    size_t localized_count = 0;
    for (const auto& level : levels) {
        const auto name = level + "_LOC";
        if (!fs::exists(localized(name))) continue;
        require(stream.load_asset_package(name), "failed to link " + name);
        sources.push_back(name);
        ++localized_count;
    }
    require(!stream.stats().tags_failed && localized_count &&
            sources.size() == levels.size() + 1 + localized_count,
            "localized package census mismatch");
    AudioInventory inv;
    std::string why;
    if (!audio_build_inventory(lk, sources, &inv, &why)) throw std::runtime_error(why);
    std::cout << language << " cues=" << inv.cue_objects << " waves=" << inv.wave_objects
              << " graph_missing=" << inv.graph_missing << " problems=" << inv.wave_problems << '\n';
    require(!inv.graph_missing && !inv.wave_problems, "incomplete audio graph");
    std::map<std::string, Package*> packages;
    for (auto& p : lk.packages()) packages.emplace(p->name(), p.get());
    std::map<Sha256Digest, std::string> files;
    uint64_t total = 0, raw = 0, subs = 0;
    std::string manifest = audio_manifest_header();
    for (auto& wave : inv.waves) {
        require(wave.subtitles.size() == size_t(wave.subtitle_count), wave.path + ": missing subtitle data");
        auto bytes = encode(*packages.at(wave.package), wave);
        subs += wave.subtitles.size();
        raw += bytes.size();
        Sha256 hash;
        hash.update(bytes.data(), bytes.size());
        auto [it, added] = files.try_emplace(hash.digest());
        if (added) {
            const auto id = files.size() - 1;
            char path[64];
            std::snprintf(path, sizeof path, "files/%03zu/%03zu.ima", id / 128, id % 128);
            it->second = path;
            if (!(id % 128)) fs::create_directories((dir / path).parent_path());
            std::ofstream out(dir / path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            out.close();
            require(out && read_file(dir / path) == bytes, wave.path + ": IMA readback failed");
            total += bytes.size();
        }
        const auto line = audio_manifest_line(wave, "ima", wave.category, it->second, uint32_t(bytes.size()));
        require(!line.empty() && line.back() == '\n', wave.path + ": invalid manifest row");
        manifest += line;
    }
    std::ofstream list(dir / "audio-manifest.txt", std::ios::binary);
    list << manifest;
    list.close();
    require(bool(list), "audio manifest write failed");
    require(audio_write_captions((dir / "audio.vst").string(), language, inv.waves),
            "audio subtitle write failed");
    AudioRuntime runtime(lk, w, *rt.vm);
    if (!runtime.initialize(AudioRuntimeOptions{dir.string()}, &why)) throw std::runtime_error(why);
    const auto& captions = runtime.mixer().captions();
    uint64_t keys = 0;
    for (uint32_t i = 0; i < captions.size(); ++i) keys += captions.at(i).count();
    require(captions.language() == language && keys == subs, "audio subtitle readback failed");
    require(runtime.ready() && runtime.stats().assets == inv.wave_objects &&
            runtime.stats().assets_resident == inv.wave_objects, "audio bank census mismatch");
    for (const auto& wave : inv.waves)
        require(runtime.mixer().has_asset(wave.package + "|" + wave.path), "missing audio key " + wave.path);
    std::cout << language << " files=" << files.size() << " bytes=" << total + manifest.size()
              << " encoded=" << total << " undeduplicated=" << raw << " subtitles=" << subs << '\n';
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc < 3) {
        std::cerr << "usage: me_sp01_cook <data root> <graph output> [--srgb-textures] [--diffuse-budget PLAN] [--max-diffuse 128|256|512] [--no-budget] [--pattern-size 128|256|512] "
                     "[--only boot,link,collision,scene[,audio]] [--chapters table] [--survey file] [--zone z0|pt2|all | "
                     "--chapter id [--set E0,E2,L0|checkpoint] [--shared-textures] [--streamed] | --backdrop map [--light 512]] [--no-highlights] [--mirrors] [--water-layers] [--no-beams-behind] [--no-late-levels] [--screens <me_screen_frames.py>] [--no-screen-times]\n";
        return 2;
    }
    std::cout << std::unitbuf;
    const fs::path data(argv[1]), input(argv[2]), stage = input / "sp01_z0", pt2_stage = input / "sp01_z2";
    const auto plain = (stage / "plain").string();
    int limit = 128;
    std::string zone, chapter, sets;
    bool shared = false, backdrop = false, late_too = true;
    int light_side = 0;
    std::set<std::string> tasks;
    std::set<std::string> refused;  // chapters that a table describes otherwise than this program
    for (int i = 3; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--shared-textures") { shared = true; continue; }
        if (key == "--no-late-levels") { late_too = false; continue; }  // the zones as before docs/engine/rule-late-levels.md
        if (key == "--streamed") { me::story_cook::Cook::streamed = true; continue; }
        if (key == "--srgb-textures") { me::story_cook::Cook::srgb_textures = true; continue; }
        if (key == "--no-budget") { me::story_cook::Cook::no_budget = true; continue; }
        if (key == "--no-screen-times") { me::story_cook::Cook::screen_times = false; continue; }
        if (key == "--water-layers") { me::story_cook::Cook::water_layers = true; continue; }
        if (key == "--no-beams-behind") { me::story_cook::Cook::beams_behind = false; continue; }
        if (key == "--mirrors") { me::story_cook::Cook::mirror_rows = true; continue; }
        if (key == "--no-highlights") { me::story_cook::Cook::highlights = false; continue; }
        require(++i < argc && *argv[i], "missing value: " + key);
        const std::string value = argv[i];
        if (key == "--max-diffuse" && (value == "128" || value == "256" || value == "512")) limit = std::stoi(value);
        else if (key == "--diffuse-budget") {
            me::story_cook::Cook::planned = true;
            std::ifstream plan(value);
            require(bool(plan), "cannot open diffuse plan " + value);
            std::string line;
            while (std::getline(plan,line)) {
                auto split = line.find('\t');
                auto cap = line.substr(0,split);
                require((cap == "256" || cap == "512") && split != std::string::npos && split+1 < line.size(),
                        "invalid diffuse plan row");
                auto& n = me::story_cook::Cook::diffuse_caps[line.substr(split+1)];
                n = std::max(n,std::stoi(cap));
            }
        }
        else if (key == "--pattern-size" && (value == "128" || value == "256" || value == "512")) me::story_cook::Cook::pattern_size = std::stoi(value);
        else if (key == "--patterns") {
            std::ifstream list(value);
            require(bool(list), "cannot read " + value);
            me::story_cook::Cook::pattern_size = 256;
            me::story_cook::Cook::chosen.emplace("", 0);  // an empty list chooses nothing
            for (std::string line; std::getline(list, line);) {
                const auto tab = line.find('\t');
                if (line.empty() || line[0] == '#') continue;
                const int size = tab == std::string::npos ? 0 : std::stoi(line.substr(tab + 1));
                require(size == 128 || size == 256 || size == 512, "invalid pattern: " + line);
                me::story_cook::Cook::chosen[line.substr(0, tab)] = size;
            }
        }
        else if (key == "--only") {
            for (const auto& task : split_list(value)) {
                require(task == "boot" || task == "link" || task == "collision" || task == "scene" || task == "audio",
                        "invalid task: " + task);
                tasks.insert(task);
            }
        }
        else if (key == "--chapter") chapter = value;
        else if (key == "--chapters") {
            std::ifstream table(value);
            require(bool(table), "cannot read " + value);
            const auto more = campaign::add_chapters(table);
            refused.insert(more.begin(), more.end());
        }
        else if (key == "--survey") {
            me::story_cook::survey.file.open(value);
            require(bool(me::story_cook::survey), "cannot write " + value);
        }
        else if (key == "--screens") {
            require(fs::is_directory(value), "no folder " + value);
            me::story_cook::Cook::screens.folder = value;
        }
        else if (key == "--set") sets = value;
        else if (key == "--backdrop") {
            // One map, one zone, no checkpoint in the map: the city behind the menus.
            std::istringstream table("chapter\t" + value + "\t" + value + "\t" + value + "\t1\ncheckpoint\tbackdrop\t0\t0\ndefault\tbackdrop\n");
            campaign::add_chapters(table);
            chapter = value;
            backdrop = true;
        }
        else if (key == "--light" && (value == "256" || value == "512" || value == "1024")) light_side = std::stoi(value);
        else if (key == "--zone" && (value == "z0" || value == "pt2" || value == "all")) zone = value;
        else throw std::runtime_error("invalid option: " + key + " " + value);
    }
    require(!me::story_cook::Cook::planned || limit == 128,
            "--diffuse-budget requires a 128 fallback");
    require(!me::story_cook::Cook::streamed || (shared && !chapter.empty() && !backdrop),
            "--streamed requires --chapter and --shared-textures");
    const auto run = [&](const char* task) { return tasks.empty() || tasks.count(task); };
    if (!chapter.empty()) {
        const auto* spec = campaign::chapter_for_id(chapter);
        require(spec && zone.empty(), "expected a valid --chapter without --zone");
        // Without its loads the scenes would lack every late level, and nothing would say so.
        require(!refused.count(spec->id), "the table of " + spec->id + " names other levels than this program: write it again");
        require(!tasks.count("audio"), "chapter audio is a separate cook");
        const auto root = input / NameTable::lower(spec->id);
        if (!me::story_cook::Cook::screens.folder.empty()) me::story_cook::Cook::screens_out = root / "screens";
        StagedPackages staged;
        const auto selection = selected_sets(*spec, sets);
        me::story_cook::ChapterLights lights;
        const auto live = run("scene") ? live_scenes(*spec, input / "plain") : std::vector<size_t>{};
        const auto needs_scene = [&](const CookSet& set) {
            return set.zone < spec->zones.size() ||
                   std::find(live.begin(), live.end(), set.zone - spec->zones.size()) != live.end();
        };
        if (run("scene") && spec->zones.size() + live.size() > 1 &&
            std::any_of(selection.begin(), selection.end(), needs_scene)) {
            survey.zone = spec->id;
            survey.run(spec->persistent, "lighting", "", [&] { lights = chapter_lights(*spec, data, input, late_too, live); });
        }
        for (const auto& set : selection) {
            const auto& levels = spec->providers(set.zone);
            const auto label = spec->provider_dir(set.zone);
            const auto dir = root / label;
            const auto packages = campaign::chapter_packages(levels);
            std::cout << spec->id << ' ' << label << ' ' << set.checkpoint << " maps=" << levels.size()
                      << " packages=" << packages.size() << '\n';
            const auto files = stage_set(data, input, dir, levels, packages, run("boot"), staged);
            const auto before = body_blob_counters();
            MeRuntime rt;
            survey.zone = spec->id + " " + label;
            if (!survey.run(levels.front(), "boot", set.checkpoint, [&] {
                    sp01::boot(rt, data.string(), files.string(), levels, "INT");
                })) {
                for (const auto& why : rt.linker.errors()) survey.add(levels.front(), "link", "", why);
                for (const auto& why : rt.instances.errors) survey.add(levels.front(), "instance", "", why);
                continue;
            }
            const auto blobs = body_blob_delta(before);
            if (run("boot"))
                require(blobs.used == packages.size() && blobs.misses.empty(), "AMB1 readback: " + blobs.misses);
            if (!run("collision") && !run("scene")) continue;  // "link" only loads the zone
            World world(rt.linker, *rt.vm);
            instance_me_meshes(world);
            std::string why;
            if (!world.adopt_levels(levels, &why)) throw std::runtime_error(why);
            if (run("collision")) {
                campaign::prepare_collision_cook(world);
                collisions(rt.linker, levels, dir / "collision", true);
            }
            if (run("scene") && !needs_scene(set)) {
                std::cout << label << " needs no scene: all pictures already covered\n";
                continue;
            }
            // Live sets already describe the whole load action. Only a restore can gain late levels.
            const auto late = late_too && set.zone < spec->zones.size() ? campaign::late_levels(*spec, levels) : Levels{};
            if (run("scene")) survey.run(levels.front(), "scene", set.checkpoint, [&] {
                const auto cook = [&](MeRuntime& runtime, World& w) {
                    cook_scene(runtime, w, data, input, dir / "scene", levels, limit, set.checkpoint,
                               spec->persistent, true, shared ? root / "textures" : fs::path{},
                               lights.maps.empty() ? nullptr : &lights, backdrop, light_side, late);
                };
                if (late.empty()) cook(rt, world);
                else {
                    // A world of its own: the boot images and the collision of the zone hold the levels of its checkpoint alone.
                    const auto all = campaign::scene_levels(*spec, levels);
                    MeRuntime runtime;
                    sp01::boot(runtime, data.string(), (input / "plain").string(), all, "INT");
                    World with(runtime.linker, *runtime.vm);
                    instance_me_meshes(with);
                    if (!with.adopt_levels(all, &why)) throw std::runtime_error(why);
                    cook(runtime, with);
                }
                lod(fs::absolute(argv[0]).parent_path(), dir / "scene", spec->persistent);
            });
        }
        return 0;
    }
    require(sets.empty() && !shared, "--set and --shared-textures require --chapter");
    if (zone.empty()) zone = "z0";
    const bool cook_z0 = zone != "pt2", cook_pt2 = zone != "z0";
    const auto first = sp01::read_levels((input / "zone0.levels").string());
    const auto last = sp01::read_levels((input / "zone2.levels").string());
    require(first.size() == 19 && last.size() == 15, "expected the GOG Edge checkpoint sets");
    if (run("boot")) stage_packages(data, input, stage, first, last);
    if (cook_pt2) {
        fs::create_directories(pt2_stage);
        fs::copy_file(input / "zone2.levels", pt2_stage / "zone2.levels", fs::copy_options::overwrite_existing);
    }
    if (cook_z0 && (run("scene") || run("collision"))) {
        MeRuntime rt;
        sp01::boot(rt, data.string(), plain, first, "INT");
        World w(rt.linker, *rt.vm);
        instance_me_meshes(w);
        std::string why;
        if (!w.adopt_levels(first, &why)) throw std::runtime_error(why);
        std::cout << "Edge_Start actors=" << w.actors().size()
                  << " graph=" << rt.linker.memory_report().accounted() << '\n';
        if (run("collision")) collisions(rt.linker, first, stage / "zone0");
        if (run("scene")) {
            cook_scene(rt, w, data, input, stage / "scene", first, limit, "Edge_Start", "Edge_p");
            lod(fs::absolute(argv[0]).parent_path(), stage / "scene", "Edge_p");
        }
    }
    if (run("collision")) {
        MeRuntime rt;
        sp01::boot(rt, data.string(), plain, last, "INT");
        World w(rt.linker, *rt.vm);
        instance_me_meshes(w);
        Levels arriving;
        for (const auto& name : last)
            if (std::find(first.begin(), first.end(), name) == first.end()) arriving.push_back(name);
        collisions(rt.linker, arriving, stage / "zone2");
    }
    if (cook_pt2 && run("scene")) {
        MeRuntime rt;
        sp01::boot(rt, data.string(), plain, last, "INT");
        World w(rt.linker, *rt.vm);
        instance_me_meshes(w);
        std::string why;
        if (!w.adopt_levels(last, &why)) throw std::runtime_error(why);
        std::cout << "News_Chopper actors=" << w.actors().size()
                  << " graph=" << rt.linker.memory_report().accounted() << '\n';
        cook_scene(rt, w, data, input, pt2_stage / "scene", last, limit, "News_Chopper", "Edge_Pt2");
        lod(fs::absolute(argv[0]).parent_path(), pt2_stage / "scene", "Edge_Pt2");
    }
    if (run("audio")) {
        for (const char* lang : {"FRA", "INT"}) {
            if (cook_z0) audio(data, input, stage, stage, first, lang);
            if (cook_pt2) audio(data, input, stage, pt2_stage, last, lang);
        }
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_sp01_cook: %s\n", e.what());
    return 1;
}
