#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/mesh.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "core/texture.h"
#include "me_texture_sample.h"

namespace amr::me {

// The vertical transform is 4V + offset. Integer offsets disappear only
// on wrapping axes. Each output row covers one source texel centre.
inline int dome_cloud_row(int y, int height, float offset, bool clamp) {
    if (!clamp) return y % height;
    return int(std::clamp(y + offset * height, 0.f, float(height - 1)));
}

inline bool dome_clamps(Object* texture, const char* axis) {
    const auto* p = texture->cls->find_prop(names().make(axis));
    if (p && p->pk == PropKind::Byte && p->ref && p->ref->kind == ObjKind::Enum && texture->props) {
        const auto& values = static_cast<const Enum*>(p->ref)->values;
        const auto i = texture->props[p->offset];
        if (i < values.size()) {
            if (values[i] == names().make("TA_Clamp")) return true;
            if (values[i] == names().make("TA_Wrap")) return false;
        }
    }
    throw std::runtime_error(texture->path() + ": unsupported sky address " + axis);
}

inline bool is_baked_dome(const std::string& path) {
    return path == "L_Skydome.Materials.M_OscarSkyVert" ||
           path == "L_Skydome.Skydomes.M_Skydome_Sunrise_pre" ||
           path == "L_Skydome.Skydomes.M_Skydome_Sunrise_Steel" ||
           path == "L_Skydome.Skydomes.M_Skydome_Sunrise2";
}

namespace dome {

inline Object* link(Object* node, const char* port, const char* kind) {
    auto* value = apt::property(node, port).field("Expression").object();
    if (!value || !value->cls || value->cls->name != names().make(kind))
        throw std::runtime_error(node->path() + ": unexpected sky input " + port);
    return value;
}

inline float number(Object* node, const char* key) {
    const float v = apt::property(node, key).as<float>(PropKind::Float, NAN);
    if (!std::isfinite(v)) throw std::runtime_error(node->path() + ": invalid sky constant " + key);
    return v;
}

using RGB = std::array<float, 3>;

struct Sunrise {
    float cloud_gain;
    RGB vertex_gain;
    float v_tile, v_pan, v_scale, offset;
};

// The gradient is multiplied by one number, or by a colour in Sunrise2.
inline RGB gain(Object* node, const char* port) {
    auto* value = apt::property(node, port).field("Expression").object();
    if (value && apt::is_a(value, "MaterialExpressionConstant3Vector"))
        return {number(value, "R"), number(value, "G"), number(value, "B")};
    const float v = number(link(node, port, "MaterialExpressionConstant"), "R");
    return {v, v, v};
}

inline Sunrise sunrise_graph(Object* material, Object* texture) {
    using apt::property;
    auto* blend = link(material, "EmissiveColor", "MaterialExpressionLinearInterpolate");
    auto* clouds = link(blend, "A", "MaterialExpressionMultiply");
    auto* gradient = link(blend, "B", "MaterialExpressionMultiply");
    auto* sample = link(clouds, "B", "MaterialExpressionTextureSample");
    link(gradient, "B", "MaterialExpressionVertexColor");
    auto mask = [](Object* node, const char* port) {
        const auto input = apt::property(node, port);
        int bits = 0;
        for (auto channel : {"MaskA", "MaskB", "MaskG", "MaskR"})
            bits = bits * 2 + input.field(channel).as<int>(PropKind::Int);
        return input.field("Mask").as<int>(PropKind::Int) ? bits : 0;
    };
    if (!texture || property(sample, "Texture").object() != texture ||
        link(blend, "Alpha", "MaterialExpressionTextureSample") != sample ||
        mask(blend, "Alpha") != 8 || mask(clouds, "B") != 7 || mask(gradient, "B") != 7)
        throw std::runtime_error("unexpected sunrise blend channels");

    auto* add = link(sample, "Coordinates", "MaterialExpressionAdd");
    auto* scale = link(add, "B", "MaterialExpressionMultiply");
    auto* tile = link(scale, "A", "MaterialExpressionConstant2Vector");
    auto* coord = property(scale, "B").field("Expression").object();
    float pan = 0.f;
    if (apt::is_a(coord, "MaterialExpressionPanner")) {
        // Steel wires a constant to Time. Apply the offset before the outer scale.
        auto* time = link(coord, "Time", "MaterialExpressionConstant");
        if (number(coord, "SpeedX") != 0.f) throw std::runtime_error("unexpected sunrise U pan");
        pan = number(coord, "SpeedY") * number(time, "R");
        coord = link(coord, "Coordinate", "MaterialExpressionTextureCoordinate");
    } else {
        coord = link(scale, "B", "MaterialExpressionTextureCoordinate");
    }
    const float offset = number(link(add, "A", "MaterialExpressionConstant"), "R");
    // U maps texel centres one-to-one after the integer wrap. V is clamped
    // only after the complete multiply/pan/multiply/add chain.
    if (property(coord, "CoordinateIndex").as<int>(PropKind::Int, -1) != 0 ||
        number(coord, "UTiling") != 1.f || number(tile, "R") != 1.f ||
        offset != std::floor(offset) || dome_clamps(texture, "AddressX") || !dome_clamps(texture, "AddressY"))
        throw std::runtime_error("unsupported sunrise sampling graph");
    return {number(link(clouds, "A", "MaterialExpressionConstant"), "R"),
            gain(gradient, "A"),
            number(coord, "VTiling"), pan, number(tile, "G"), offset};
}

constexpr int steel_height = 256;
constexpr int steel_cap_rows = 2;
constexpr float cap_end = float(steel_cap_rows) / steel_height;

// Steel's pole disk shares UVs with the sunrise but has its own vertices.
// Flood from the highest point so this is independent of export/index order.
inline void separate_cap(RenderMesh& mesh, const Sunrise& graph) {
    auto& vertices = mesh.vertices;
    if (vertices.empty() || mesh.indices.size() % 3) throw std::runtime_error("invalid Steel dome");
    const auto apex = std::max_element(vertices.begin(), vertices.end(),
        [](const auto& a, const auto& b) { return a.pos.z < b.pos.z; });
    std::vector<std::vector<uint32_t>> edges(vertices.size());
    for (size_t i = 0; i < mesh.indices.size(); i += 3)
        for (int j = 0; j < 3; ++j)
            edges.at(mesh.indices[i+j]).push_back(mesh.indices[i+(j+1)%3]);
    std::vector<bool> cap(vertices.size());
    std::vector<size_t> pending{size_t(apex - vertices.begin())};
    while (!pending.empty()) {
        const auto i = pending.back();
        pending.pop_back();
        if (cap.at(i)) continue;
        cap[i] = true;
        for (auto neighbor : edges[i]) pending.push_back(neighbor);
    }
    float lo = 1.f, hi = 0.f, pole = 1.f, bottom = apex->pos.z, top = -INFINITY;
    for (size_t i = 0; i < vertices.size(); ++i) {
        const auto& p = vertices[i];
        if (cap[i]) {
            lo = std::min(lo, p.v);
            hi = std::max(hi, p.v);
            bottom = std::min(bottom, p.pos.z);
        } else {
            pole = std::min(pole, p.v);
            top = std::max(top, p.pos.z);
        }
    }
    // Both old and new V intervals sample exactly the same clamped row.
    // Leave the third row for the hemisphere's bilinear footprint.
    if (!(std::isfinite(top) && top <= bottom && pole >= (steel_cap_rows + .5f) / steel_height && lo < hi &&
          graph.v_tile > 0.f && graph.v_scale > 0.f &&
          (std::max(hi, cap_end) * graph.v_tile + graph.v_pan) * graph.v_scale + graph.offset <= 0.f))
        throw std::runtime_error("unsupported Steel cap geometry or cloud coordinates");
    if (hi <= cap_end) return;  // already prepared
    for (size_t i = 0; i < vertices.size(); ++i)
        if (cap[i]) vertices[i].v = cap_end * ((vertices[i].v - lo) / (hi - lo));
}

// Check triangle interiors, even for an island too small to hit a texel
// centre. Shared edges and the collapsed triangles at Flight's pole are OK.
inline void check_layout(const RenderMesh& mesh) {
    struct Point { double u, v; };
    struct Triangle {
        Point p[3];
        double left, right, low, high;
    };
    auto side = [](Point a, Point b, Point p) {
        return (b.u - a.u) * (p.v - a.v) - (b.v - a.v) * (p.u - a.u);
    };
    auto separated = [&](const Triangle& a, const Triangle& b) {
        for (int i = 0; i < 3; ++i) {
            const auto x = a.p[i], y = a.p[(i+1)%3];
            if (side(x, y, b.p[0]) <= 0 && side(x, y, b.p[1]) <= 0 && side(x, y, b.p[2]) <= 0)
                return true;
        }
        return false;
    };
    std::vector<Triangle> triangles;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        Triangle t{};
        for (int j = 0; j < 3; ++j) {
            const auto& v = mesh.vertices.at(mesh.indices[i+j]);
            t.p[j] = {v.u, v.v};
        }
        const double area = side(t.p[0], t.p[1], t.p[2]);
        if (area == 0) continue;
        if (area < 0) std::swap(t.p[1], t.p[2]);
        t.left = std::min({t.p[0].u, t.p[1].u, t.p[2].u});
        t.right = std::max({t.p[0].u, t.p[1].u, t.p[2].u});
        t.low = std::min({t.p[0].v, t.p[1].v, t.p[2].v});
        t.high = std::max({t.p[0].v, t.p[1].v, t.p[2].v});
        triangles.push_back(t);
        if (t.right > 1.) {
            for (auto& p : t.p) p.u -= 1.;
            t.left -= 1.;
            t.right -= 1.;
            triangles.push_back(t);
        }
    }
    std::sort(triangles.begin(), triangles.end(), [](const auto& a, const auto& b) { return a.left < b.left; });
    for (auto a = triangles.begin(); a != triangles.end(); ++a)
        for (auto b = a+1; b != triangles.end() && b->left < a->right; ++b)
            if (a->low < b->high && b->low < a->high && !separated(*a, *b) && !separated(*b, *a))
                throw std::runtime_error("overlapping sunrise UV triangles");
}

// Both domes vary around each latitude. Interpolate the actual indexed
// triangles in UV0, including Steel's last strip across the U=1 seam.
inline std::vector<RGB> gradient(const RenderMesh& mesh, int w, int h, int cap_rows = 0) {
    if (mesh.indices.size() % 3 || mesh.vertex_colors.size() != mesh.vertices.size())
        throw std::runtime_error("invalid sunrise geometry");
    // Both meshes use one revolution with at most one extra seam strip.
    // Bound the raster extents before converting coordinates to integers.
    for (const auto& v : mesh.vertices)
        if (!(v.u >= 0.f && v.u <= 2.f && v.v >= 0.f && v.v <= 1.f))
            throw std::runtime_error("invalid sunrise UV");
    check_layout(mesh);
    std::vector<RGB> colors(size_t(w) * h, RGB{-1.f, -1.f, -1.f});
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto* indices = &mesh.indices[i];
        const auto& a = mesh.vertices.at(indices[0]);
        const auto& b = mesh.vertices.at(indices[1]);
        const auto& c = mesh.vertices.at(indices[2]);
        const float bu = b.u - a.u, bv = b.v - a.v, cu = c.u - a.u, cv = c.v - a.v;
        const float det = bu * cv - bv * cu;
        if (det == 0.f) continue;  // collapsed pole triangles
        const int x0 = int(std::ceil(w * std::min({a.u, b.u, c.u}) - .5f));
        const int x1 = int(std::floor(w * std::max({a.u, b.u, c.u}) - .5f));
        const int y0 = int(std::ceil(h * std::min({a.v, b.v, c.v}) - .5f));
        const int y1 = int(std::floor(h * std::max({a.v, b.v, c.v}) - .5f));
        for (int y = y0; y <= y1; ++y) {
            const float v = (y + .5f) / h - a.v;
            for (int x = x0; x <= x1; ++x) {
                const float u = (x + .5f) / w - a.u;
                const float s = (u * cv - v * cu) / det, t = (bu * v - bv * u) / det;
                if (s < -1e-6f || t < -1e-6f || s + t > 1.f + 1e-6f) continue;
                auto& rgb = colors[y * w + x % w];
                if (rgb[0] >= 0.f) continue;  // already filled by the adjoining triangle
                for (int k = 0; k < 3; ++k) {
                    auto channel = [&](int j) {
                        return float((mesh.vertex_colors[indices[j]] >> (16 - 8 * k)) & 255);
                    };
                    rgb[k] = (channel(0) * (1.f - s - t) + channel(1) * s + channel(2) * t) / 255.f;
                }
            }
        }
    }
    // Extend the disk sideways, and the hemisphere up to its own guard row.
    // Never pad the hemisphere with texels belonging to the disk.
    for (int y = 0; y < cap_rows; ++y) {
        auto row = colors.begin() + y*w;
        auto first = std::find_if(row, row+w, [](const auto& c) { return c[0] >= 0.f; });
        if (first == row+w) throw std::runtime_error("missing sunrise cap");
        std::fill(row, first, *first);
        for (auto it = first+1; it != row+w; ++it)
            if ((*it)[0] < 0.f) *it = *(it-1);
    }
    int gap = -1;
    for (int x = 0; x < w; ++x) {
        int prev = cap_rows - 1;
        for (int y = cap_rows; y < h; ++y) {
            if (colors[y*w+x][0] < 0.f) continue;
            for (int j = prev + 1; j < y; ++j)
                colors[j*w+x] = colors[(prev < cap_rows || y-j < j-prev ? y : prev)*w+x];
            prev = y;
        }
        if (prev < cap_rows) {
            if (gap >= 0 || w < 3) throw std::runtime_error("missing sunrise UV column");
            gap = x;
            continue;
        }
        for (int j = prev + 1; j < h; ++j) colors[j*w+x] = colors[prev*w+x];
    }
    // The seam of Sunrise2 has no triangle from U .00684 to .00716, and that hides one texel centre. No pixel
    // of the dome is there, but the filter of the two columns beside it reads it.
    if (gap >= 0)
        for (int y = cap_rows; y < h; ++y)
            for (int k = 0; k < 3; ++k)
                colors[y*w+gap][k] = (colors[y*w+(gap+w-1)%w][k] + colors[y*w+(gap+1)%w][k]) / 2.f;
    return colors;
}

inline TextureData bake_sunrise(const std::string& name, const Sunrise& graph,
                                const RenderMesh& mesh, const TextureData& clouds, bool steel = false) {
    const auto it = std::find_if(clouds.mips.begin(), clouds.mips.end(),
                                 [](const auto& m) { return m.width <= 2048; });
    if (it == clouds.mips.end()) throw std::runtime_error("missing sunrise cloud mip");
    const auto& src = *it;
    // Keep the bake within Oscar's 2 MiB. Both graphs span roughly
    // two source heights per dome (1.8675 and 2.139).
    const int w = src.width;
    std::vector<uint8_t> rgba;
    std::string why;
    if (w < 1 || src.height < 1 || src.height > 128 || (steel && src.height != steel_height / 2) ||
        !decode_texture_mip(src, clouds.format, &rgba, &why) || rgba.size() != size_t(w)*src.height*4)
        throw std::runtime_error("invalid sunrise clouds: " + why);
    const int h = src.height * 2;
    const auto colors = gradient(mesh, w, h, steel ? steel_cap_rows : 0);
    float linear[256];
    for (int i = 0; i < 256; ++i) linear[i] = clouds.srgb ? pc_srgb_sample(uint8_t(i)) : i / 255.f;

    TextureData sky;
    sky.name = name;
    sky.clamp_v = true;
    sky.format = TextureFormat::RGB9E5;
    auto& mip = sky.mips.emplace_back();
    sky.width = mip.width = w;
    sky.height = mip.height = h;
    mip.data.resize(size_t(w)*h*4);
    for (int y = 0; y < h; ++y) {
        const float v = (y + .5f) / h;
        const float tv = (v * graph.v_tile + graph.v_pan) * graph.v_scale + graph.offset;
        const float row = std::clamp(tv * src.height - .5f, 0.f, float(src.height - 1));
        const int lo = int(row), hi = std::min(lo + 1, src.height - 1);
        const float f = row - lo;
        for (int x = 0; x < w; ++x) {
            const auto* a = &rgba[(lo*w+x)*4];
            const auto* b = &rgba[(hi*w+x)*4];
            const float alpha = (a[3] + f * (b[3] - a[3])) / 255.f;
            RGB result;
            for (int k = 0; k < 3; ++k) {
                const float cloud = graph.cloud_gain * (linear[a[k]] + f * (linear[b[k]] - linear[a[k]]));
                const float vertex = graph.vertex_gain[k] * colors[y*w+x][k];
                result[k] = cloud + alpha * (vertex - cloud);
            }
            const auto packed = encode_rgb9e5(result[0], result[1], result[2]);
            std::memcpy(&mip.data[(y*w+x)*4], &packed, 4);
        }
    }
    return sky;
}

}  // namespace dome

// Use the prepared mesh for both the bake and the scene vertex export.
inline void prepare_dome_mesh(Object* material, RenderMesh& mesh) {
    if (material && material->path() == "L_Skydome.Skydomes.M_Skydome_Sunrise_Steel") {
        auto* blend = dome::link(material, "EmissiveColor", "MaterialExpressionLinearInterpolate");
        auto* sample = dome::link(blend, "Alpha", "MaterialExpressionTextureSample");
        dome::separate_cap(mesh, dome::sunrise_graph(material, apt::property(sample, "Texture").object()));
    }
}

// Select after component overrides. Repeated draws still need prepared UVs
// when the material slot (and thus the baked texture) is already cached.
inline const RenderMesh& dome_section_mesh(Object* material, const RenderMesh& mesh, RenderMesh& local) {
    if (!material || !is_baked_dome(material->path())) return mesh;
    local = mesh;
    prepare_dome_mesh(material, local);
    return local;
}

inline TextureData bake_dome(Object* material, const RenderMesh& mesh, Object* texture,
                             const TextureData& clouds) {
    using dome::link;
    using dome::number;
    const std::string path = material ? material->path() : "";
    if (!is_baked_dome(path)) throw std::runtime_error("unsupported dome material: " + path);
    if (path != "L_Skydome.Materials.M_OscarSkyVert")
        return dome::bake_sunrise(names().str(material->name), dome::sunrise_graph(material, texture), mesh, clouds,
                                  path == "L_Skydome.Skydomes.M_Skydome_Sunrise_Steel");

    // Keep Oscar's latitude interpolation, source mip selection and arithmetic.
    auto* product = link(material, "EmissiveColor", "MaterialExpressionMultiply");
    const float gain = number(link(product, "A", "MaterialExpressionConstant"), "R");
    auto* blend = link(product, "B", "MaterialExpressionLinearInterpolate");
    auto* sample = link(blend, "A", "MaterialExpressionTextureSample");
    auto* tint = link(blend, "B", "MaterialExpressionMultiply");
    link(tint, "A", "MaterialExpressionVertexColor");
    auto* rgb = link(tint, "B", "MaterialExpressionConstant3Vector");
    const float color[] = {number(rgb, "R"), number(rgb, "G"), number(rgb, "B")};
    auto* shift = link(sample, "Coordinates", "MaterialExpressionAdd");
    const float offset = number(link(shift, "A", "MaterialExpressionConstant"), "R");
    auto* uv = link(shift, "B", "MaterialExpressionMultiply");
    link(uv, "B", "MaterialExpressionTextureCoordinate");
    auto* tile = link(uv, "A", "MaterialExpressionConstant2Vector");
    const auto* tp = sample->cls->find_prop(names().make("Texture"));
    Object* source = nullptr;
    if (tp && tp->pk == PropKind::Object && sample->props)
        std::memcpy(&source, sample->props + tp->offset, sizeof source);
    if (source != texture || !texture || link(blend, "Alpha", "MaterialExpressionTextureSample") != sample ||
        offset != std::floor(offset) || number(tile, "R") != 1.f || number(tile, "G") != 4.f)
        throw std::runtime_error("unsupported dome sampling graph");

    if (dome_clamps(texture, "AddressX") && offset != 0.f)
        throw std::runtime_error("expected a wrapping sky longitude");
    const bool clamp_y = dome_clamps(texture, "AddressY");
    std::map<float, std::array<float, 3>> rings;
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const auto packed = mesh.vertex_colors.at(i);
        auto& ring = rings[mesh.vertices[i].v];
        for (int c = 0; c < 3; ++c)
            ring[c] = color[c] * float((packed >> (16 - 8 * c)) & 255) / 255.f;
    }
    if (rings.size() < 2) throw std::runtime_error("missing dome color gradient");
    const auto it = std::find_if(clouds.mips.begin(), clouds.mips.end(),
                                 [](const auto& m) { return m.width <= 1024; });
    if (it == clouds.mips.end() || it->width < 1 || it->height < 1 || it->height > 512)
        throw std::runtime_error("invalid dome cloud texture");
    std::string why;
    std::vector<uint8_t> rgba;
    if (!decode_texture_mip(*it, clouds.format, &rgba, &why)) throw std::runtime_error(why);
    TextureData sky;
    sky.name = "OscarSky";
    sky.clamp_v = true;  // the poles are distinct even with wrapping source clouds
    sky.format = TextureFormat::RGB9E5;
    auto& mip = sky.mips.emplace_back();
    sky.width = mip.width = it->width;
    sky.height = mip.height = it->height * 4;
    mip.data.resize(size_t(mip.width) * mip.height * 4);
    for (int y = 0; y < mip.height; ++y) {
        const int row = dome_cloud_row(y, it->height, offset, clamp_y);
        const float v = (y + .5f) / mip.height;
        auto hi = rings.lower_bound(v);
        if (hi == rings.end()) --hi;
        const auto lo = hi == rings.begin() ? hi : std::prev(hi);
        const float t = hi == lo ? 0.f : std::clamp((v - lo->first) / (hi->first - lo->first), 0.f, 1.f);
        for (int x = 0; x < mip.width; ++x) {
            const auto* src = rgba.data() + (row * it->width + x) * 4;
            const float alpha = src[3] / 255.f;
            float result[3];
            for (int k = 0; k < 3; ++k) {
                const float background = lo->second[k] + t * (hi->second[k] - lo->second[k]);
                const float cloud = clouds.srgb ? pc_srgb_sample(src[k]) : src[k] / 255.f;
                result[k] = gain * (cloud + alpha * (background - cloud));
            }
            const auto pixel = encode_rgb9e5(result[0], result[1], result[2]);
            std::memcpy(mip.data.data() + size_t(y * mip.width + x) * 4, &pixel, 4);
        }
    }
    return sky;
}

inline TextureData bake_dome(Object* material, RenderMesh& mesh, Object* texture,
                             const TextureData& clouds) {
    prepare_dome_mesh(material, mesh);
    return bake_dome(material, static_cast<const RenderMesh&>(mesh), texture, clouds);
}
}  // namespace amr::me
