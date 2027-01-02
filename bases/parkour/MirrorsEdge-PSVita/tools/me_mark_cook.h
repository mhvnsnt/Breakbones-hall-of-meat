// The pictures of the marks that scripts put on the walls (bullets): one sheet for a chapter, and the cell of each material.
// core/me_decal_marks.h places them, docs/engine/rule-bullet-marks.md
#pragma once

#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/linker.h"
#include "core/material.h"
#include "core/particle_source.h"
#include "me_decal_cook.h"

namespace amr::me {

constexpr int kMarkCell = 64;     // texels a side: a mark is 6 to 30 units wide
constexpr int kMarkLevels = 5;    // down to 4 texels a cell, so that no cell leaks into the next

struct MarkPicture {
    std::string path;
    std::vector<float> factor;  // kMarkCell squared, three numbers each. A mark that shines: the light that it adds
    float most = 0, least = 1;
    bool shines = false;
    float power = 0;            // of 1 - normal * way to the eye, for one that shines. 0: the same from everywhere
};

// A decal of a level is placed by its designer and cooked with the walls. The others wait for a script.
inline bool script_decal(Object* o) {
    return o && o->cls && o->export_index >= 0 && apt::is_a(o, "DecalComponent") && !(o->outer && apt::is_a(o->outer, "DecalActor"));
}

// The physical material whose impacts leave this decal, and the one that a surface asks for its impacts.
inline Object* impact_of(Object* decal) {
    while (decal && !apt::is_a(decal, "PhysicalMaterial")) decal = decal->outer;
    return decal;
}
inline Object* impact_on(Object* material) {
    Object* on = nullptr;
    for (int i = 0; i < 16 && material && !on; ++i) {
        on = apt::property(material, "PhysMaterial").object();
        material = apt::is_a(material, "Material") ? nullptr : apt::property(material, "Parent").object();
    }
    for (int i = 0; i < 16 && on && !apt::property(on, "PhysicalMaterialProperty").object(); ++i) on = apt::property(on, "Parent").object();
    return on;
}

// A program over the square of the decal, `side` texels a side: the mean of its picture under each texel.
template<class Load>
bool mark_texels(const graph::Program& program, const Load& load, int side, std::vector<float>& out) {
    std::vector<float> linear;
    const auto baked = graph::bake(program, load, side, nullptr, 0, 0, graph::scalar(1), false, true, 0, .5f, &linear);
    if (!baked.valid) return false;
    const bool flat = baked.image.mips.empty();
    const int w = flat ? 1 : baked.image.mips[0].width, h = flat ? 1 : baked.image.mips[0].height;
    if (!flat && linear.size() < size_t(w) * h * 3) return false;
    // A picture that repeats holds less or more than the square.
    const float u = flat ? 1.f : baked.uv.u, v = flat ? 1.f : baked.uv.v;
    out.resize(size_t(side) * side * 3);
    const auto span = [&](int at, float rate, int size) {
        const int first = int(std::floor(at * rate * size / side)), last = int(std::ceil((at + 1) * rate * size / side));
        return std::pair<int, int>{first, std::max(first + 1, last)};
    };
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const auto [x0, x1] = span(x, u, w);
            const auto [y0, y1] = span(y, v, h);
            for (int k = 0; k < 3; ++k) {
                double sum = 0;
                for (int b = y0; b < y1; ++b)
                    for (int a = x0; a < x1; ++a) sum += flat ? baked.solid[k] : linear[(size_t(b % h) * w + a % w) * 3 + k];
                out[(size_t(y) * side + x) * 3 + k] = float(sum / ((x1 - x0) * (y1 - y0)));
            }
        }
    return true;
}

// The mean colour of the surfaces that leave the impacts of `physical`, in linear light. False when no material does.
template<class Load>
bool mark_ground(Linker& lk, Object* physical, const Load& load, float mean[3], int* surfaces) {
    double sum[3]{};
    *surfaces = 0;
    for (size_t i = 0; physical && i < lk.packages().size(); ++i)
        for (auto* o : lk.package_exports(i)) {
            if (!o || !o->cls || o->export_index < 0 || !apt::is_a(o, "MaterialInterface") || impact_on(o) != physical) continue;
            const auto blend = resolve_material(lk, o).blend;
            if (blend != MaterialBlend::Opaque && blend != MaterialBlend::Masked) continue;
            auto program = graph::Compiler(o, graph::Settings{}).compile(blend);
            program.alpha = program.glow = -1;
            std::vector<float> all;
            if (program.color_error || program.color < 0 || program.emitter || (graph::streams(program, 4) & (graph::view_input | graph::vertex_input)) ||
                !mark_texels(program, load, 16, all)) continue;
            for (size_t t = 0; t < all.size(); ++t) sum[t % 3] += all[t] / 256;
            ++*surfaces;
        }
    for (int k = 0; k < 3; ++k) mean[k] = *surfaces ? float(sum[k] / *surfaces) : 0.f;
    return mean[0] > 0 && mean[1] > 0 && mean[2] > 0;
}

// Three kinds. One multiplies the frame. One is cut out and takes light, as a bullet hole in wood: the light on it is
// the light on the surface around it, so the frame times its colour over the mean colour of such surfaces. One adds light, on glass.
template<class Load>
bool mark_picture(Linker& lk, Object* decal, Object* material, const Load& load, MarkPicture& out, std::string& why) {
    const auto info = resolve_material(lk, material);
    const auto model = apt::property(LevelDecals<int, int>::base_of(material), "LightingModel");
    const bool unlit = model.data && model.as<uint8_t>(PropKind::Byte) == 2;
    const bool cut = info.blend == MaterialBlend::Masked && !unlit;
    out.shines = info.blend == MaterialBlend::Additive && unlit;
    if (!cut && !out.shines && !(info.blend == MaterialBlend::Modulate && unlit)) return why = std::string("no way to draw it: ") + material_blend_name(info.blend), false;
    auto program = graph::Compiler(material, graph::Settings{}).compile(info.blend);
    if (!program.complete() || program.color < 0 || program.emitter) return why = program.error.empty() ? "its colour is no picture" : program.error, false;
    out.path = material->path();
    if (out.shines) {
        // The eye comes in through Fresnel only, once. The picture is taken as seen along the wall, where it is 1.
        int turns = 0;
        for (auto& n : program.code) {
            if (n.op != graph::Op::Fresnel) continue;
            out.power = n.value[0];
            ++turns;
        }
        const auto seen = [&](float strength) {
            auto p = program;
            for (auto& n : p.code)
                if (n.op == graph::Op::Fresnel) n = {graph::Op::Constant, 0, 0, 0, graph::scalar(strength)};
            for (auto& n : p.code) n.streams &= ~graph::view_input;
            return p;
        };
        std::vector<float> half;
        if (turns > 1 || !mark_texels(seen(1), load, kMarkCell, out.factor) || !mark_texels(seen(.5f), load, kMarkCell, half)) return why = "its light depends on the eye in another way", false;
        for (size_t i = 0; turns && i < half.size(); ++i)
            if (std::fabs(half[i] * 2 - out.factor[i]) > .002f) return why = "its light does not go with the angle", false;
    } else {
        if (graph::streams(program, 4) & graph::view_input) return why = "its colour depends on the eye", false;
        if (cut) {
            float ground[3];
            int surfaces = 0;
            if (!mark_ground(lk, impact_of(decal), load, ground, &surfaces)) return why = "no surface leaves it", false;
            auto mask = program;
            mask.color = program.alpha, mask.alpha = mask.glow = -1;
            program.alpha = program.glow = -1;
            constexpr int fine = kMarkCell * 4;
            std::vector<float> colour, holds;
            if (mask.color < 0 || !mark_texels(program, load, fine, colour) || !mark_texels(mask, load, fine, holds)) return why = "the picture cannot be baked", false;
            out.factor.assign(size_t(kMarkCell) * kMarkCell * 3, 0.f);
            for (size_t i = 0; i < colour.size(); ++i) {
                const size_t t = i / 3, x = t % fine / 4, y = t / fine / 4;
                out.factor[(y * kMarkCell + x) * 3 + i % 3] += (holds[t * 3] < program.clip ? 1.f : colour[i] / ground[i % 3]) / 16;
            }
            std::printf("mark %s lies on %d surfaces of mean %.3f %.3f %.3f\n", out.path.c_str(), surfaces, ground[0], ground[1], ground[2]);
        } else if (!mark_texels(program, load, kMarkCell, out.factor)) return why = "the picture cannot be baked", false;
    }
    for (const float value : out.factor) out.most = std::max(out.most, value), out.least = std::min(out.least, value);
    return true;
}

// All pictures on one sheet, `across` cells a row.
inline TextureData mark_sheet(const std::vector<MarkPicture>& all, int across, bool* brightens) {
    TextureData sheet;
    const int side = across * kMarkCell;
    std::vector<float> linear(size_t(side) * side * 3, 1.f);
    *brightens = false;
    for (size_t i = 0; i < all.size(); ++i) {
        const int left = int(i) % across * kMarkCell, top = int(i) / across * kMarkCell;
        *brightens = *brightens || all[i].most > 1.001f;
        for (int y = 0; y < kMarkCell; ++y)
            std::copy_n(&all[i].factor[size_t(y) * kMarkCell * 3], kMarkCell * 3, &linear[(size_t(top + y) * side + left) * 3]);
    }
    sheet.name = "marks";
    sheet.width = sheet.height = side;
    for (int level = 0; level < kMarkLevels; ++level) {
        TextureMip mip;
        mip.width = mip.height = side >> level;
        sheet.mips.push_back(std::move(mip));
    }
    write_roots(sheet, std::move(linear), *brightens);
    return sheet;
}

// The sheet of the marks that shine: light in the code of the frame, as tex_add_f reads it. `gain` keeps the brightest one below 1.
inline TextureData shine_sheet(const std::vector<MarkPicture>& all, int across, float* gain) {
    const int side = across * kMarkCell;
    *gain = 0;
    for (const auto& one : all) *gain = std::max(*gain, one.most);
    std::vector<float> linear(size_t(side) * side * 3, 0.f);
    for (size_t i = 0; i < all.size(); ++i)
        for (int y = 0; y < kMarkCell; ++y)
            for (int x = 0; x < kMarkCell * 3; ++x)
                linear[(size_t(int(i) / across * kMarkCell + y) * side + int(i) % across * kMarkCell) * 3 + x] =
                    *gain > 0 ? all[i].factor[size_t(y) * kMarkCell * 3 + x] / *gain : 0.f;
    auto sheet = encode_linear_bc1("shines", std::move(linear), side, side);
    if (sheet.mips.size() > size_t(kMarkLevels)) sheet.mips.resize(kMarkLevels);
    return sheet;
}

}  // namespace amr::me
