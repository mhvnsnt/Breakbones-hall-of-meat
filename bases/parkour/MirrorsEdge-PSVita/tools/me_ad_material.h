#pragma once

// Offline evaluation of the two campaign billboard graphs. This keeps
// the level shader at one colour sample, plus the usual lighting.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/material.h"
#include "core/package.h"
#include "core/particle_source.h"
#include "core/texture.h"
#include "host/bc1_encode.h"
#include "me_material_parameters.h"
#include "me_texture_sample.h"

namespace amr::me {

struct AdMaterial {
    Object* mask = nullptr;
    Object* dirt = nullptr;
    std::array<float, 3> color{}, metal{};
    float dirt_factor = 0.f, emission = 0.f;
    float frame_dirt = 1.f;
    int metal_channel = 0, dirt_channel = 1;
    bool old = false;
    bool invert = true;
};

namespace ads {

inline int picture_limit(int usual, const std::string& material, const std::map<std::string, int>& chosen) {
    // A billboard has one picture for all meshes and zones using this material.
    const auto it = chosen.find("ad|" + material);
    return it == chosen.end() ? usual : std::max(usual, it->second);
}

inline int channel(int bits) {
    for (int i = 0; i < 4; ++i) if (bits == (1 << i)) return i;
    throw std::runtime_error("expected a single advertisement mask channel");
}

}  // namespace ads

inline AdMaterial ad_material(const MaterialInfo& info) {
    using apt::property;
    AdMaterial out;
    Object* base = info.material;
    std::vector<Object*> instances;
    for (int depth = 0; depth < 16 && apt::is_a(base, "MaterialInstance"); ++depth) {
        instances.push_back(base);
        base = property(base, "Parent").object();
    }
    if (!base || !base->package || !base->package->summary().is_me()) return out;
    out.old = base->path() == "M_ads.M_Ad_OLD_BaseMat";
    if (!out.old && base->path() != "M_Advertisement.M_Ad_BaseMat") return out;
    if (!info.texture || info.uv_channel != 1 || info.uv_scale[0] != 1.f || info.uv_scale[1] != 1.f)
        throw std::runtime_error(info.name + ": invalid advertisement input");

    const auto expressions = property(base, "Expressions");
    auto find = [&](Name key) -> Object* {
        for (int i = 0; i < expressions.array().num; ++i) {
            Object* e = expressions.element(i).object();
            if (property(e, "ParameterName").as<Name>(PropKind::Name) == key) return e;
        }
        throw std::runtime_error(base->path() + ": missing " + names().str(key));
    };
    auto value = [&](const char* name, const char* list, const char* field = "DefaultValue") {
        const Name key = names().make(name);
        for (Object* instance : instances) {
            const auto v = params::parameter(instance, list, key);
            if (v.data) return v;
        }
        return property(find(key), field);
    };
    std::vector<std::vector<uint8_t>> permutations(instances.size());
    for (size_t i = 0; i < instances.size(); ++i) {
        auto* obj = instances[i];
        if (!property(obj, "bHasStaticPermutationResource").flag()) continue;
        if (!obj->package || obj->export_index < 0 ||
            !obj->package->read_native_export(obj->export_index, permutations[i]))
            throw std::runtime_error(obj->path() + ": missing static material parameters");
    }
    auto setting = [&](const char* name, bool mask = false) {
        const auto key = names().make(name);
        Object* e = find(key);
        for (size_t i = 0; i < instances.size(); ++i) {
            const int v = params::static_value(instances[i], permutations[i], e, key, mask);
            if (v >= 0) return v;
        }
        if (!mask) return int(property(e, "DefaultValue").flag());
        int bits = 0;
        for (auto k : {"DefaultA", "DefaultB", "DefaultG", "DefaultR"})
            bits = bits * 2 + int(property(e, k).flag());
        return bits;
    };
    auto scalar = [&](const char* name) {
        return value(name, "ScalarParameterValues").as<float>(PropKind::Float, -1.f);
    };
    if (setting("FullColorTexture"))
        throw std::runtime_error(info.name + ": unsupported billboard permutation");
    if (!out.old) {
        out.invert = setting("Invert");
        out.frame_dirt = scalar("Frame&Dirt On/Off");
    }
    out.metal_channel = ads::channel(setting("MetalMask", true));
    out.dirt_channel = ads::channel(setting("Dirtmask", true));
    out.mask = value("DirtTexture", "TextureParameterValues", "Texture").object();
    auto color = [&](const char* name) {
        const auto c = value(name, "VectorParameterValues")
                           .as<std::array<float, 3>>(PropKind::Struct, {-1.f, -1.f, -1.f});
        for (auto v : c)
            if (!std::isfinite(v) || v < 0.f) throw std::runtime_error(info.name + ": invalid " + name);
        return c;
    };
    out.color = color("AdColor");
    out.metal = color("MetalColor");
    out.dirt_factor = scalar("DirtFactor");
    out.emission = scalar("EmissiveAmount");
    out.dirt = out.mask;
    if (out.old) {
        // The legacy graph samples the dirt at 0.8 times UV1, independently
        // of the override used for its metal mask.
        out.dirt = nullptr;
        for (int i = 0; i < expressions.array().num; ++i) {
            auto* sample = expressions.element(i).object();
            auto* uv = property(sample, "Coordinates").field("Expression").object();
            if (!uv || property(uv, "CoordinateIndex").as<int32_t>(PropKind::Int) != 1 ||
                property(uv, "UTiling").as<float>(PropKind::Float) != .8f ||
                property(uv, "VTiling").as<float>(PropKind::Float) != .8f) continue;
            auto* tex = property(sample, "Texture").object();
            if (tex && tex->name == names().make("T_Ad_Dirt_M")) out.dirt = tex;
        }
    }
    if (!out.mask || !out.dirt || !(out.frame_dirt >= 0.f && out.frame_dirt <= 1.f) ||
        !(out.emission >= 0.f && out.emission <= 1.f) ||
        !(out.dirt_factor >= 0.f && out.dirt_factor <= 1.f))
        throw std::runtime_error(info.name + ": invalid billboard layers");
    return out;
}

namespace ads {

// Source texture flags describe PC sampling. Filter after conversion to
// linear light, with wrapped coordinates at the borders.
struct Plane {
    int w, h;
    std::vector<uint8_t> pixels;
    float linear[256];

    enum class Source { Pc, CookedGraph, Movie };
    explicit Plane(const TextureData& data, Source source = Source::Pc) {
        if (data.mips.empty()) throw std::runtime_error(data.name + ": missing billboard mip");
        const auto& m = data.mips.front();
        w = m.width;
        h = m.height;
        std::string why;
        if (w < 1 || h < 1 || !decode_texture_mip(m, data.format, &pixels, &why) ||
            pixels.size() != size_t(w) * h * 4)
            throw std::runtime_error(data.name + ": invalid billboard texture " + why);
        for (int i = 0; i < 256; ++i) {
            const float u = i / 255.f;
            linear[i] = !data.srgb ? u : source == Source::CookedGraph
                ? vita::xbox_gamma_to_linear_fast(u) : source == Source::Movie
                ? std::pow(u, 2.2f) : pc_srgb_sample(uint8_t(i));
        }
    }
    float at(int x, int y, int c) const {
        const auto byte = pixels[4 * (size_t(y)*w + x) + c];
        return c == 3 ? byte / 255.f : linear[byte];
    }
    float sample(float u, float v, int c, bool clamp_u = false, bool clamp_v = false) const {
        if (clamp_u) u = std::clamp(u,0.f,1.f);
        if (clamp_v) v = std::clamp(v,0.f,1.f);
        const float x = u*w - .5f, y = v*h - .5f;
        const int px = int(std::floor(x)), py = int(std::floor(y));
        auto tap = [](int i, int size, bool clamp) {
            return clamp ? std::clamp(i,0,size-1) : (i+size)%size;
        };
        const int x0 = tap(px,w,clamp_u), x1 = tap(px+1,w,clamp_u);
        const int y0 = tap(py,h,clamp_v), y1 = tap(py+1,h,clamp_v);
        const float fx = x-px, fy = y-py;
        return (1.f-fy)*((1.f-fx)*at(x0, y0, c) + fx*at(x1, y0, c)) +
                     fy*((1.f-fx)*at(x0, y1, c) + fx*at(x1, y1, c));
    }
};

inline float diffuse(const AdMaterial& ad, int c, float image, float dirt, float metal) {
    // M_Ad_BaseMat switches the RGB operands before applying dirt and
    // metal. The legacy graph always uses the second branch on green.
    const float t = ad.old ? 1.f - image : image;
    const float logo = ad.invert ? t + (1.f - t) * ad.color[c] : (1.f - t) + t * ad.color[c];
    // Both component masks read lerp(DirtTexture, 1, 1 - Frame&Dirt).
    dirt += (1.f - dirt) * (1.f - ad.frame_dirt);
    metal += (1.f - metal) * (1.f - ad.frame_dirt);
    const float aged = logo * (ad.dirt_factor + (1.f - ad.dirt_factor) * dirt);
    return ad.metal[c] + (aged - ad.metal[c]) * metal;
}

}  // namespace ads

template<class Load>
TextureData bake_ad(const AdMaterial& ad, const TextureData& texture, Load load) {
    const ads::Plane source(texture), mask(load(ad.mask));
    std::unique_ptr<ads::Plane> other;
    if (ad.dirt != ad.mask) other = std::make_unique<ads::Plane>(load(ad.dirt));
    const auto& layer = other ? *other : mask;
    const float tile = ad.old ? .8f : 1.f;
    std::vector<float> rgb(size_t(source.w) * source.h * 3);
    for (int y = 0; y < source.h; ++y) {
        for (int x = 0; x < source.w; ++x) {
            const float u = (x + .5f) / source.w, v = (y + .5f) / source.h;
            const float dirt = layer.sample(tile*u, tile*v, ad.dirt_channel);
            const float metal = mask.sample(u, v, ad.metal_channel);
            for (int c = 0; c < 3; ++c) {
                const float t = source.at(x, y, ad.old ? 1 : c);
                rgb[3*(size_t(y)*source.w + x) + c] = ads::diffuse(ad, c, t, dirt, metal);
            }
        }
    }
    return encode_linear_bc1(texture.name, std::move(rgb), source.w, source.h);
}

}  // namespace amr::me
