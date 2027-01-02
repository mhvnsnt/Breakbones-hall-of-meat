// Static scene pass for the supplied PC packages. Link once; use the actual
// component defaults, local overrides and cross-level material references.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "core/collision.h"
#include "core/material.h"
#include "core/me_placement.h"
#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/props.h"
#include "core/cache_hash.h"
#include "core/world.h"
#include "me_ad_material.h"
#include "me_decal_cook.h"
#include "me_surface_effect.h"
#include "me_diffuse_material.h"
#include "me_lightmaps.h"
#include "me_scene_writer.h"
#include "me_sky.h"
#include "vita/me_scene_material.h"
#include "vita/scene_batch.h"
#include "vita/scene_qualification.h"

namespace fs = std::filesystem;
namespace amr::me {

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
    float m[16]{};
    bool mirrored = false;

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
    for (int i = 0; i < 256; ++i) linear[i] = std::pow(i / 255.f, 2.2f);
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
                    rgb[i][c] = uint8_t(std::lround(255 * std::pow(value, 1.f / 2.2f)));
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
        const float a = mask.srgb && channel != 3 ? std::pow(i / 255.f, 2.2f) : i / 255.f;
        const float mapped = a < clip ? a / clip : 1 + (a - clip) / (1 - clip);
        alpha[i] = uint8_t(std::lround(mapped * 7.5f));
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

struct Cook {
    Linker& lk;
    fs::path assets, dst;
    LightPages pages;
    TextureCacheSet owners;
    vita::SceneData scene;
    std::ofstream levels, views, manifest;
    std::map<Object*, RenderMesh> meshes;
    std::map<Object*, MaterialInfo> materials;
    std::vector<float> emission;
    Object* sky_cube = nullptr;
    std::map<Object*, graph::Program> programs;
    std::map<std::tuple<Object*, bool, Object*, bool, bool, unsigned, const RenderMesh*, unsigned, unsigned>, int> slots;
    std::map<std::string, int> textures;
    std::map<Sha256Digest, int> texture_hashes;
    int texture_dedups = 0;
    int placed = 0, hidden = 0, absent = 0, overrides = 0, vertex_lit = 0, atlas_lit = 0;
    int models = 0, bsp_faces = 0, num_views = 0, starts = 0, override_lists = 0;
    int override_slots = 0, non_null_slots = 0, loi_actors = 0, loi_draws = 0;

    LevelDecals<Cook, Transform> decals{*this};  // me_decal_cook.h
    std::map<int, MaterialCoordinates> baked_uv;  // of the materials with a picture of their own

    int max_diffuse = 256;
    int max_backdrop = 256;

    static bool is_backdrop_texture(const Object* obj, const std::string& mat_name) {
        if (mat_name.compare(0, 16, "M_Advertisement.") == 0 ||
            mat_name.compare(0, 8, "M_Logos.") == 0 ||
            mat_name.compare(0, 6, "M_ads.") == 0 ||
            mat_name.compare(0, 10, "P_SP00.Ad_") == 0 ||
            mat_name.compare(0, 13, "P_Commercial.") == 0)
            return false;
        if (mat_name.compare(0, 8, "B_Vista.") == 0 ||
            mat_name.compare(0, 5, "B_BD_") == 0)
            return true;
        if (obj && obj->package && obj->package->name().find("_Bac") != std::string::npos)
            return true;
        return false;
    }

    Cook(Linker& linker, const fs::path& input, const fs::path& output, int diffuse_limit = 256)
        : lk(linker), assets(input), dst(output), pages(input), owners("", TexturePlatform::GogPC),
          max_diffuse(diffuse_limit), max_backdrop(std::min(diffuse_limit, 256)) {
        scene.flags = vita::kScene16BitLocalIndices | vita::kSceneZUp |
                      vita::kSceneBakedWorldTransforms | vita::kSceneBakedIrradiance |
                      vita::kSceneDistinctMaterials;
        std::fill_n(scene.bounds_min, 3, INFINITY);
        std::fill_n(scene.bounds_max, 3, -INFINITY);
        for (auto* file : {&levels, &views, &manifest})
            file->exceptions(std::ios::failbit | std::ios::badbit);
        levels.open(dst / "source-map.csv");
        levels << "first_index,index_count,level\n";
        views.open(dst / "SP00.vsc.views");
        views << std::setprecision(9);
        manifest.open(dst / "materials.tsv");
        manifest << "material\tflags\ttexture\trule\n";
        decals.open(dst / "decals.tsv");
    }

    TextureData source(Object* obj, int limit = -1) {
        const int cap = limit > 0 ? limit : max_diffuse;
        const auto name = asset_name(obj);
        TextureData t;
        std::string error;
        // Script packages also export shared assets such as DefaultDiffuse.
        // Those are outside the seven map packages covered by me_cook_assets.
        const bool level = obj->package->name().compare(0, 9, "Tutorial_") == 0;
        if (level ? !read_vita_texture((assets / name).string(), &t, &error)
                  : !load_texture(obj, owners, cap, &t, &error))
            throw std::runtime_error(obj->path() + ": " + error);
        size_t first = 0;
        while (first + 1 < t.mips.size() && std::max(t.mips[first].width, t.mips[first].height) > cap)
            ++first;
        t.first_mip += int(first);
        t.mips.erase(t.mips.begin(), t.mips.begin() + first);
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

    int texture(const MaterialInfo& info, const std::string& mat_name, const AdMaterial& ad) {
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
        if (auto it = textures.find(name); it != textures.end()) return it->second;
        const int cap = is_backdrop_texture(obj, mat_name) ? max_backdrop : max_diffuse;
        auto t = source(obj, cap);
        if (ad.mask) t = bake_ad(ad, t, [&](Object* layer) { return source(layer, cap); });
        if (pack) pack_cutout(t, source(info.opacity_texture, cap), info.opacity_channel, info.opacity_clip);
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

    MaterialInfo& look_of(Object* obj) {
        auto [entry, added] = materials.try_emplace(obj);
        if (added) entry->second = resolve_material(lk, obj);
        return entry->second;
    }

    // The picture of a decal that multiplies the frame.
    std::string decal_picture(Object* obj, const RenderMesh& mesh, vita::SceneMaterial& mat) {
        const auto program = graph::Compiler(obj, graph::Settings{}).compile(MaterialBlend::Modulate);
        const auto load = [&](Object* layer) { return source(layer); };
        std::string rule, why;
        const auto factor = bake_decal_factor(program, load, max_diffuse, &mesh, 0, unsigned(mesh.indices.size()), rule);
        if (!factor.valid) throw std::runtime_error(mat.name + ": decal not baked" + rule);
        const auto name = "Graph-" + sha256_hex(texture_digest(factor.image)) + ".vtex";
        auto [id, insert] = textures.emplace(name, int(scene.textures.size()));
        if (insert) {
            if (!write_vita_texture(factor.image, (dst / name).string(), &why)) throw std::runtime_error(why);
            scene.textures.push_back(name);
        }
        const int at = int(scene.materials.size());
        baked_uv.emplace(at, factor.uv);
        if (factor.brightens) decals.brightening.insert(at);
        decal_look(mat);
        mat.texture_index = id->second;
        return rule;
    }

    bool picture(const MaterialInfo& info, const graph::Program& p, const RenderMesh* mesh,
                 unsigned first, unsigned count, bool lit, bool shaded, bool loi,
                 vita::SceneMaterial& mat, std::string& rule) {
        const auto failure = [&](const std::string& why) {
            rule = "fallback " + info.rule + " diagnostic=" + why;
            return false;
        };
        if (!info.material) return failure("missing-material");
        // The renderer scrolls red over stationary green before multiplying
        // the two channels. A precombined BC3 alpha cannot feed that pass.
        if (vita::MeAirlinerTrail::matches(mat)) {
            rule = "runtime panned red times stationary green";
            return false;
        }
        if (!p.complete() || (p.color < 0 && p.alpha < 0))
            return failure(!p.error.empty() ? p.error : p.code.empty() ? "blend-not-compiled" : "no-colour-input");
        if (p.emitter || (graph::streams(p,4) & graph::view_input))
            return failure(p.emitter ? "runtime-emitter" : "runtime-view");
        if (graph::direct_runner(info,p,mesh)) {
            rule = "graph runner lighting" + p.trace;
            return false;
        }
        if (p.color >= 0 && p.alpha < 0 && p.glow < 0 && info.blend == MaterialBlend::Opaque &&
            graph::same_sample(info,p,mesh,p.color)) {
            rule = "graph direct sample" + p.trace;
            return false;
        }
        const int cap = is_backdrop_texture(info.texture,mat.name) ? max_backdrop : max_diffuse;
        const bool room = !p.fades && info.blend != MaterialBlend::Modulate;
        const auto headroom = !room ? graph::Headroom::None : lit ? graph::Headroom::Encoded : graph::Headroom::Linear;
        auto out = graph::bake_section(info,p,[this](Object* tex, int size) { return source(tex,size); },
                                       cap,mesh,first,count,graph::scalar(1),lit || loi,shaded,headroom,0,.5f,false,true);
        if (!out.valid) return failure("unrepresentable-UV-or-value");
        if (loi && out.image.mips.empty()) return failure("runner-solid-tint");
        rule = "graph" + p.trace + " UV" + std::to_string(out.uv.channel);
        if (out.averaged) rule += std::string(" diagnostic=averaged-") + out.averaged;
        baked_uv.emplace(int(scene.materials.size()),out.uv);
        if (out.chart_request) rule += " diagnostic=chart-resolution-loss";
        if (p.glow >= 0) {
            emission.back() = out.emission;
            rule += " irradiance=" + std::to_string(out.emission);
        }
        if (out.opacity) mat.flags |= vita::kMaterialConstantOpacity | (uint32_t(*out.opacity*255+.5f)<<8);
        if (out.image.mips.empty()) {
            mat.flags |= vita::SceneMaterial::kBaseTint;
            std::copy_n(out.solid.begin(),3,mat.loi_color);
            rule += " solid";
        } else {
            if (out.tint > 1) {
                mat.flags |= vita::SceneMaterial::kBaseTint;
                std::fill_n(mat.loi_color,3,out.tint);
                rule += " tint=" + std::to_string(out.tint);
            }
            graph::describe_image(mat,out,rule);
            mat.texture_index = store(out.image,"Graph-" + sha256_hex(texture_digest(out.image)) + ".vtex",info,false);
        }
        return true;
    }

    int material(Object* obj, bool lit, bool shaded, Object* loi_actor, const RenderMesh* mesh,
                 unsigned first, unsigned count) {
        const auto& info = look_of(obj);
        const bool multiplies = decals.drawing && info.blend == MaterialBlend::Modulate;
        // The blended pass pulls decals towards the eye and preserves the receiver's depth.
        const bool decal_pass = multiplies || (decals.drawing && (info.blend == MaterialBlend::Masked || info.blend == MaterialBlend::Opaque));
        const bool loi = loi_actor && info.has_loi_strength && info.has_loi_color;
        if (loi) ++loi_draws;
        const auto ad = ad_material(info);
        vita::SceneMaterial mat;
        mat.name = obj ? obj->path() : "None";
        if (info.blend == MaterialBlend::Translucent) mat.flags |= vita::kMaterialTranslucent;
        const bool roof = mat.name == "M_Rooftops.M_C_RooftopsMat_01";
        const bool special = roof || is_baked_dome(mat.name) || ad.mask || decals.drawing ||
                             info.rule == "paired opacity/diffuse lerps (near cutout)";
        auto [entry, added] = programs.try_emplace(special ? nullptr : obj);
        auto& p = entry->second;
        if (added && !special && obj) {
            graph::Settings settings;
            settings.load = [this](Object* tex) { return source(tex,64); };
            settings.sky = sky_cube;
            settings.highlight = true;
            settings.unlit_opacity = true;
            p = graph::Compiler(obj,settings).compile(info.blend);
            const bool view_opacity = info.blend == MaterialBlend::Translucent && p.alpha >= 0 &&
                                      (p.code[p.alpha].streams & graph::view_input);
            if (!p.complete() || view_opacity) {
                settings.still = true;
                auto still = graph::Compiler(obj,settings).compile(info.blend);
                if (still.complete() && !(graph::streams(still,4) & graph::view_input)) {
                    if (view_opacity) {
                        // Only the colour is static. A single depth must not become a constant opacity.
                        still.alpha = -1;
                        still.trace += " diagnostic=runtime-view-opacity";
                    } else {
                        still.trace += " diagnostic=still-picture " + p.error;
                    }
                    p = std::move(still);
                }
            }
        }
        // A chart or a distance fade depends on the actual section, even for the same material.
        const unsigned used = special ? 0 : graph::streams(p,graph::coordinate_count(mesh));
        const bool section = !special && (p.fades || (used & graph::vertex_input) || (used & (used-1)));
        auto key = std::make_tuple(obj,lit,loi ? loi_actor : nullptr,decal_pass,shaded && p.glow >= 0,
                                   used,section ? mesh : nullptr,section ? first : 0,section ? count : 0);
        auto [it, fresh] = slots.emplace(key,int(scene.materials.size()));
        if (!fresh) return it->second;
        emission.push_back(ad.emission);
        std::string rule = info.rule;
        bool compiled = false;
        if (roof) {
            Object *dirt = nullptr, *mask = nullptr;
            if (!me_roof_inputs(info, dirt, mask)) throw std::runtime_error("unexpected PC roof graph");
            // Tutorial_p and Tutorial_Bac export the same material and
            // identical layers. Share their 8x8 repeat on the GPU.
            const std::string filename = "RoofLayers.vtex";
            auto [id, insert] = textures.emplace(filename, int(scene.textures.size()));
            if (insert) {
                auto roof = bake_roof(source(info.texture), source(dirt), source(mask));
                std::string why;
                if (!write_vita_texture(roof, (dst / filename).string(), &why)) throw std::runtime_error(why);
                scene.textures.push_back(filename);
            }
            mat.texture_index = id->second;
            baked_uv.emplace(it->second, MaterialCoordinates{1,.125f,.125f});
            rule = "UV1 lerp(DiffuseMap, Dirtmap, Dirtmap.a * (1-MaskDirt.g))";
        } else if (is_baked_dome(mat.name)) {
            TextureData clouds;
            std::string why;
            if (!mesh || !read_vita_texture((assets / asset_name(info.texture)).string(), &clouds, &why))
                throw std::runtime_error("missing sky mesh or clouds: " + why);
            auto sky = bake_dome(obj, *mesh, info.texture, clouds);
            const std::string filename = sky.name + ".vtex";
            if (!write_vita_texture(sky, (dst / filename).string(), &why)) throw std::runtime_error(why);
            mat.texture_index = int(scene.textures.size());
            scene.textures.push_back(filename);
            rule = "emissive cloud and dome vertex gradient";
        } else if (multiplies) {
            rule = decal_picture(obj, *mesh, mat);
        } else {
            if (!special) compiled = picture(info,p,mesh,first,count,lit,shaded,loi,mat,rule);
            if (!compiled) mat.texture_index = texture(info, mat.name, ad);
            if (decals.drawing) rule = "decal " + rule;
            if (ad.mask) rule = "UV1 billboard colour, dirt, metal and emissive";
        }
        if (decal_pass && !multiplies) mat.flags |= vita::kMaterialTranslucent;
        if (info.two_sided) mat.flags |= vita::kMaterialTwoSided;
        if (lit) mat.flags |= vita::kMaterialVertexLight;
        if (loi) {
            scene.flags |= vita::kSceneRunnerActors;
            mat.runner_actor = loi_actor->path();
            mat.flags |= vita::kMaterialRunnerVision;
            std::copy_n(info.loi_color, 3, mat.loi_color);
        }
        switch (info.blend) {
        case MaterialBlend::Masked: mat.flags |= vita::kMaterialMasked; break;
        case MaterialBlend::Translucent: break;
        case MaterialBlend::Additive: mat.flags |= vita::kMaterialAdditive; break;
        case MaterialBlend::Modulate: mat.flags |= vita::kMaterialModulate; break;
        case MaterialBlend::Opaque: break;
        }
        if (!multiplies) {
            vita::apply_me_opacity(mat, obj);
            const uint32_t gain = mat.flags & 0xff0000u;
            vita::apply_me_runner_lighting(mat, info);
            if (compiled) mat.flags = (mat.flags & ~0xff0000u) | gain;
            if (!compiled && !ad.mask) me::apply_diffuse_tint(mat, info);
        }
        const auto coordinates=baked_uv.find(it->second);
        const auto uv=coordinates==baked_uv.end() ? info.coordinates_for_mesh(mesh ? mesh->num_tex_coords : 0) : coordinates->second;
        graph::surface_effect(mat,obj,uv,!vita::MeAirlinerTrail::matches(mat),[this](Object* texture){ return source(texture,128); },rule);
        manifest << mat.name << '\t' << mat.flags << '\t'
                 << (mat.texture_index < 0 ? "-" : scene.textures[mat.texture_index]) << '\t' << rule << '\n';
        scene.materials.push_back(std::move(mat));
        return it->second;
    }

    void emit(const std::string& level, const std::vector<RenderVertex>& verts,
              const std::vector<uint32_t>& indices, uint32_t first, uint32_t count, Object* mat,
              const Transform* pose, const MeLightMap* light = nullptr, int channel = 0,
              const RenderMesh* mesh = nullptr, Object* loi_actor = nullptr) {
        if (!count) return;
        const bool vertex = light && light->type == MeLightMap::Type::Vertex;
        vita::SceneDraw draw;
        draw.flags = pose ? 0 : 1;
        draw.first_vertex = uint32_t(scene.vertices.size());
        draw.first_index = uint32_t(scene.indices.size());
        draw.index_count = count;
        mat = diffuse::surface_material(lk,mat);
        draw.material_index = material(mat, vertex, light && light->type != MeLightMap::Type::None, loi_actor, mesh, first, count);
        const auto& info = materials.at(mat);
        const auto baked = baked_uv.find(draw.material_index);
        const auto coord = baked == baked_uv.end() ? info.coordinates_for_mesh(mesh ? mesh->num_tex_coords : 0) : baked->second;
        if (coord.channel && (!mesh || unsigned(coord.channel) >= mesh->num_tex_coords))
            throw std::runtime_error(info.name + ": missing cutout or colour UV channel");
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
                const int uv = coord.channel;
                // BSP has no RenderMesh, and never more than two channels.
                const auto pair = [&](int c) {
                    return c == 0 ? std::array{src.u, src.v} : c == 1 ? std::array{src.u2, src.v2} : mesh->uv(id, c);
                };
                const auto shift = mesh || uv ? std::array{0.f, 0.f}
                                              : bsp_uv_shift(verts[indices[j - (j - first) % 3]], coord.u, coord.v);
                v.u = float_to_half(pair(uv)[0] * coord.u - shift[0]);
                v.v = float_to_half(pair(uv)[1] * coord.v - shift[1]);
                if (vertex) vertex_light(v, *light, id, emission.at(draw.material_index));
                else if (light && light->type == MeLightMap::Type::Atlas) {
                    v.u2 = float_to_half(pair(channel)[0]);
                    v.v2 = float_to_half(pair(channel)[1]);
                }
                scene.vertices.push_back(v);
            }
            scene.indices.push_back(uint16_t(index));
            if (pose && pose->mirrored && (j - first) % 3 == 2)
                std::iter_swap(scene.indices.end() - 1, scene.indices.end() - 2);
        }
        levels << draw.first_index << ',' << count << ',' << level << '\n';
        scene.draws.push_back(draw);
    }

    void emit_section(const std::string& level, const RenderMesh& mesh, const RenderSection& section,
                      Object* mat, const Transform* pose, const MeLightMap* light, Object* loi_actor) {
        // Overrides can reuse the same cached mesh with another material.
        // Bake and export from the same UVs without changing that shared mesh.
        RenderMesh prepared;
        const RenderMesh* source = &mesh;
        if (mat && is_baked_dome(mat->path())) {
            prepared = mesh;
            prepare_dome_mesh(mat, prepared);
            source = &prepared;
        }
        emit(level, source->vertices, source->indices, section.first_index, section.index_count,
             mat, pose, light, mesh.lightmap_channel, source, loi_actor);
    }

    void component(Object* obj) {
        auto* asset = value<Object*>(obj, "StaticMesh", PropKind::Object);
        if (!asset || !obj->outer || !obj->outer->cls) { ++absent; return; }
        const auto owner = obj->outer->cls->name;
        const auto array = value<ScriptArray>(obj, "Materials", PropKind::Array);
        if (array.num > 0) ++override_lists;
        override_slots += array.num;
        for (int i = 0; i < array.num; ++i)
            if (static_cast<Object**>(array.data)[i]) ++non_null_slots;
        const bool mobile = owner == names().make("InterpActor");
        const bool hidden_game = flag(obj, "HiddenGame") || flag(obj->outer, "bHidden");
        if ((!mobile && hidden_game) || owner == names().make("CameraActor")) {
            ++hidden;
            return;
        }
        auto& mesh = meshes[asset];
        std::string why;
        if (!mesh.ok && !load_static_mesh(lk, asset, &mesh, &why))
            throw std::runtime_error(asset->path() + ": " + why);
        std::vector<MeLightMap> lods;
        auto* source = obj->export_index < 0 ? obj->archetype : obj;
        if (!read_me_lightmaps(lk, source, &lods, &why)) throw std::runtime_error(obj->path() + ": " + why);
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
        const Transform pose(obj);
        const bool loi_actor = flag(obj->outer, "bLOIObject");
        if (loi_actor) ++loi_actors;
        for (const auto& s : mesh.sections) {
            Object* mat = s.material;
            if (array.data && s.source_index >= 0 && s.source_index < array.num) {
                auto* replacement = static_cast<Object**>(array.data)[s.source_index];
                if (replacement) { mat = replacement; ++overrides; }
            }
            emit_section(obj->package->name(), mesh, s, mat, &pose, light, loi_actor ? obj->outer : nullptr);
        }
        if (scene.draws.size() == first_draw) throw std::runtime_error(obj->path() + ": empty mesh");
        if (mobile) {
            SceneBinding binding;
            if (!capture_scene_binding(obj, &binding))
                throw std::runtime_error(obj->path() + ": unsupported InterpActor binding");
            for (size_t j = first_draw; j < scene.draws.size(); ++j) {
                scene.draws[j].binding_index = int32_t(scene.bindings.size());
                if (hidden_game) scene.draws[j].flags |= vita::kSceneInitiallyHidden;
            }
            scene.bindings.push_back(std::move(binding));
        }
        if (light && light->type == MeLightMap::Type::Atlas) {
            pages.bind_mesh(scene, *light, asset->path() + " UV" + std::to_string(channel) + " " + obj->path(),
                            first_vertex, first_draw, emission);
            ++atlas_lit;
        }
        decals.project(obj, mesh.vertices, mesh.indices, 0, mesh.indices.size(), &pose);
        decals.follow(obj, first_draw, mobile ? int32_t(scene.bindings.size()) - 1 : -1);
        ++placed;
    }

    void collect(Object* obj) {
        if (!obj || !obj->cls || !obj->package || obj->export_index < 0) return;
        const auto kind = obj->cls->name;
        if (kind == names().make("StaticMeshComponent") && me_placed_actor(obj->outer) &&
            !(obj->flags & RF_ArchetypeObject)) component(obj);
        if (auto* inherited = me_inherited_mesh(obj)) component(inherited);
        if (kind == names().make("Model") && obj->outer && obj->outer->cls &&
            obj->outer->cls->name == names().make("Level")) {
            BspMesh bsp;
            std::string why;
            if (!load_bsp(lk, obj, &bsp, &why)) throw std::runtime_error(obj->path() + ": " + why);
            BspLighting lighting(lk, obj, bsp, [](const MeLightMap&) {});
            for (const auto& d : bsp.draws) {
                emit(obj->package->name(), bsp.vertices, bsp.indices, d.first_index, d.index_count,
                     d.material, nullptr, &lighting.lights.at(d.node), 1);
                scene.draws.back().lightmap_index = lighting.binding(pages, scene, d.node);
                decals.project(lighting.receivers.at(d.node), bsp.vertices, bsp.indices, d.first_index, d.index_count,
                               nullptr, scene.draws.back().lightmap_index);
            }
            ++models;
            bsp_faces += int(bsp.triangles);
        }
        // Qualification views use the authored start checkpoint and two
        // tutorial starts. These are not gameplay spawn/eye transforms.
        if (kind == names().make("TdCheckpoint") ||
            (kind == names().make("TdTutorialStart") && starts++ < 2)) {
            const auto pos = value<Vec3>(obj, "Location", PropKind::Struct);
            const auto rot = value<Rot3>(obj, "Rotation", PropKind::Struct);
            views << pos.x << ' ' << pos.y << ' ' << pos.z << ' ' << int16_t(rot.yaw) * (360. / 65536)
                  << ' ' << int16_t(rot.pitch) * (360. / 65536) << " 90\n";
            ++num_views;
        }
    }

    void finish() {
        decals.rest();
        levels.close(); views.close(); manifest.close();
        std::printf("placements=%d absent=%d hidden=%d overrides=%d atlas=%d vertex=%d BSP=%d/%d views=%d\n",
                    placed, absent, hidden, overrides, atlas_lit, vertex_lit, models, bsp_faces, num_views);
        std::printf("SP00 bindings=%zu material_lists=%d\n", scene.bindings.size(), override_lists);
        std::printf("SP00 slots=%d non_null=%d LOI actors=%d draws=%d\n",
                    override_slots, non_null_slots, loi_actors, loi_draws);
        if (models != 7 || num_views != 3 || atlas_lit != 1492 || !vertex_lit || !overrides ||
            scene.bindings.size() != 29 || override_lists != 480 || override_slots != 608 ||
            non_null_slots != 552 || overrides != 533)
            throw std::runtime_error("incomplete SP00 graph");
        pages.bake(scene, dst);
        const auto path = dst / "SP00.vsc";
        write_scene(path, scene);
        vita::SceneData reread, mapped;
        std::string error;
        if (!vita::load_scene_file(path.string(), &reread, &error) ||
            !vita::batch_irradiance_scene(reread, &mapped, &error))
            throw std::runtime_error("scene validation: " + error);
        if (scene.triangle_count() != mapped.triangle_count() || scene.indices != reread.indices)
            throw std::runtime_error("draw topology lost in roundtrip");
        if (scene.bindings.size() != reread.bindings.size() || scene.draws.size() != reread.draws.size())
            throw std::runtime_error("draw or binding count changed in roundtrip");
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            const auto& a = scene.materials[i];
            const auto& b = reread.materials.at(i);
            if (a.name != b.name || a.runner_actor != b.runner_actor ||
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
        size_t arena = 0;
        for (const auto& name : reread.textures) {
            vita_check(name, arena);
        }
        std::printf("VSC1 vertices=%zu triangles=%zu draws=%zu textured=%zu batches=%zu materials=%zu "
                    "masked=%zu translucent=%zu additive=%zu two_sided=%zu VTX1=%zu dedup=%d arena=%zu\n",
                    scene.vertices.size(), scene.triangle_count(), scene.draws.size(), scene.textured_draws(),
                    mapped.draws.size(), scene.materials.size(), scene.masked_draws(), scene.translucent_draws(),
                    scene.additive_draws(), scene.two_sided_draws(), scene.textures.size(), texture_dedups, arena);
    }

    void vita_check(const std::string& name, size_t& arena) const {
        VitaTextureChain chain;
        std::string why;
        if (!scan_vita_texture_chain((dst / name).string(), &chain, &why))
            throw std::runtime_error(name + ": " + why);
        arena += vita_texture_scene_arena_bytes(chain, true);
    }
};
}  // namespace amr::me

int main(int argc, char** argv) try {
    if (argc != 4 && argc != 6) {
        std::fprintf(stderr, "usage: me_cook_scene <data root> <full VTX1 dir> <new output dir> [--max-diffuse 256|512]\n");
        return 2;
    }
    int max_diffuse = 256;
    if (argc == 6) {
        const std::string key = argv[4], value = argv[5];
        if (key != "--max-diffuse" || (value != "256" && value != "512")) {
            std::fprintf(stderr, "invalid option: %s %s\n", key.c_str(), value.c_str());
            return 2;
        }
        max_diffuse = std::stoi(value);
    }
    if (!fs::is_directory(argv[2]) || !fs::create_directory(argv[3]))
        throw std::runtime_error("expected existing VTX1 directory and new external destination");
    amr::MeRuntime runtime;
    const auto log = [](const std::string& message) { std::puts(message.c_str()); };
    if (!runtime.boot(argv[1], "INT", log, amr::MeRuntime::Use::OfflineCook)) return 1;
    amr::World world(runtime.linker, *runtime.vm);
    amr::instance_me_meshes(world);
    amr::MePost post;
    std::string why;
    if (!amr::read_me_post(runtime.linker, "Tutorial_p", post, why)) throw std::runtime_error(why);
    const amr::MePostCurve curve(post);
    std::printf("WorldInfo exposure %.3f..%.3f curve(0.5) %.5f %.5f %.5f\n",
                post.low, post.high, curve.evaluate(.5f, 0), curve.evaluate(.5f, 1), curve.evaluate(.5f, 2));
    amr::me::Cook cook(runtime.linker, argv[2], argv[3], max_diffuse);
    for (const auto& file : fs::recursive_directory_iterator(fs::path(argv[1]) / "game/TdGame/CookedPC")) {
        if (file.is_regular_file() && amr::NameTable::lower(file.path().extension().string()) == ".upk")
            cook.owners.add_pc_owner(file.path().stem().string(), file.path().string());
    }
    const auto each = [&](auto&& visit) {
        for (size_t n = 0; n < runtime.linker.packages().size(); ++n) {
            if (runtime.linker.packages()[n]->name().compare(0, 9, "Tutorial_") != 0) continue;
            for (auto* obj : runtime.linker.package_exports(n)) visit(obj);
        }
    };
    each([&](auto* obj) {
        if (obj && obj->cls && obj->cls->name == amr::names().make("WorldInfo") &&
            obj->package->name() == "Tutorial_p")
            cook.sky_cube = amr::apt::property(obj,"CubeMapOverride").object();
        cook.decals.find(obj);
    });
    std::printf("sky cube %s\n", cook.sky_cube ? cook.sky_cube->path().c_str() : "none");
    each([&](auto* obj) { cook.collect(obj); });
    cook.finish();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_cook_scene: %s\n", e.what());
    return 1;
}
