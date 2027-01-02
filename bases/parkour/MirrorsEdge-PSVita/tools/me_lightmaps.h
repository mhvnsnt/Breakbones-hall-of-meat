#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/mesh.h"
#include "core/package.h"
#include "core/texture.h"
#include "vita/scene_file.h"
#include "vita/pc_post_math.h"
#include "me_texture_sample.h"

namespace amr::me {

inline constexpr char kVertexEmissionRamp[] = "Vertex emission";

inline std::string asset_name(const Object* obj) {
    if (!obj || !obj->package || obj->export_index < 0) throw std::runtime_error("missing local export");
    return obj->package->name() + "-" + std::to_string(obj->export_index + 1) + ".vtex";
}

// The atlas planes hold sRGB samples. The base pass (SM3 cache 0x00b0cbf0) only
// multiplies them by their scales, because D3D9 has already decoded them: the
// PC game sets D3DSAMP_SRGBTEXTURE on every LightMapTextures sampler.
inline float atlas_sample(uint8_t code) {
    return pc_srgb_sample(code);
}

// Packed vertex FColors are decoded by the vertex shader (0x00e9c795). The scales are per plane and per channel.
// A flat normal has squared basis weights 1/3, irrespective of storage.
inline float directional_light(const uint8_t samples[3], const float scales[][3],
                               int channel, bool vertex, float emission) {
    float sum = 0;
    for (int p = 0; p < 3; ++p) {
        const float u = samples[p] / 255.f;
        const float linear = vertex ? std::pow(std::max(.0001f, u), 2.2f) : atlas_sample(samples[p]);
        sum += linear * scales[p][channel];
    }
    const float result = sum / 3.f + emission;
    if (!std::isfinite(result) || result < 0) throw std::runtime_error("invalid directional lighting");
    return result;
}

// The renderer shows a surface without any light at full brightness. The PC shows it black.
inline MeLightMap black_light(size_t vertices) {
    MeLightMap out;
    out.type = MeLightMap::Type::Vertex;
    out.directional.resize(vertices);
    return out;
}

inline void vertex_light(vita::SceneVertex& v, const MeLightMap& lm, size_t index, float emission = 0.f) {
    // tex_vc_v expands this encoding for dynamic emission. Keep the exponent
    // fixed even if the user changes the final display gamma.
    const auto& packed = lm.directional.at(index);
    uint16_t color[4] = {0, 0, 0, float_to_half(1.f)};
    for (int c = 0; c < 3; ++c) {
        uint8_t samples[3];
        for (int p = 0; p < 3; ++p) samples[p] = uint8_t(packed[p] >> (8 * (2 - c)));
        const float linear = directional_light(samples, lm.scales, c, true, emission);
        color[c] = vita::positive_half(std::pow(linear, 1.f / 2.2f));
    }
    std::memcpy(reinterpret_cast<uint8_t*>(&v) + 16, color, sizeof color);
}

// Add light to a vertex that vertex_light() already wrote.
inline void add_vertex_light(vita::SceneVertex& v, const std::array<float, 3>& light) {
    uint16_t color[3];
    std::memcpy(color, reinterpret_cast<uint8_t*>(&v) + 16, sizeof color);
    for (int c = 0; c < 3; ++c) {
        const float linear = std::pow(half_to_float(color[c]), 2.2f) + light[c];
        if (!std::isfinite(linear) || linear < 0) throw std::runtime_error("invalid vertex lighting");
        color[c] = vita::positive_half(std::pow(linear, 1.f / 2.2f));
    }
    std::memcpy(reinterpret_cast<uint8_t*>(&v) + 16, color, sizeof color);
}

// One axis of a chart: source texels lo..hi become `count` texels of a packed page, with a border.
// `step` source texels share a packed one when the chart is larger than a page: the towers of
// Scraper_p tile their light channel 8 by 35 times, so one placement reads several pages of light.
struct ChartAxis {
    int lo, count, step;
    ChartAxis(int first, int last, int texels) : lo(first), count((last - first + texels) / texels + 2), step(texels) {}
    // Packed coordinate = source coordinate / step + bias, both in texels with centers at .5.
    float bias() const { return 1 - float(lo) / step; }
    int source(int packed, int size) const {
        const int at = lo + std::clamp(packed - 1, 0, count - 3) * step + step / 2;
        // A texture address wraps by default. Only a chart larger than a page needs it.
        return step > 1 ? ((at % size) + size) % size : std::clamp(at, 0, size - 1);
    }
};

// The level cook asks in which texel a vertex is (scene_chunk_cook.h, Chart::include). On the centre of a texel the
// rounding of a float answers, and that depends on where the chart is in its page: one level then has two forms in two
// zones, and the pack refuses it. So move such a vertex by a few thousandths of a texel. From 1/16 on the product of a
// half and a size up to 1024 fits a float together with the place, so there is nothing to round.
inline uint16_t off_texel_centre(uint16_t uv, int texels) {
    for (;; ++uv) {
        if (half_to_float(uv) >= 1.f / 16) return uv;
        const float at = half_to_float(uv) * texels - .5f;
        if (std::abs(at - std::round(at)) >= 1.f / 512) return uv;
    }
}

// A colour that lies once over a surface and multiplies its light: see me_spread_layer.h.
struct Stain {
    float density[2] = {};  // the texels that it needs for one unit of the light UV
    std::function<std::vector<std::array<float, 3>>(int w, int h, std::array<float, 2> origin, std::array<float, 2> size)> paint;
};

// Repack only the sampled portions of the three directional pages. Charts
// sharing a source page have independent scales, including at their borders.
class LightPages {
    struct Image {
        int w, h;
        std::vector<uint8_t> rgba;
    };
    // One piece of a surface with a stain.
    struct Part {
        int at[2], texels[2];               // in the chart
        std::array<float, 2> origin, extent;  // in the light UV
        float from[2], texel[2];            // the place of its first texel and the size of one, in texels of the planes
        int low[2], high[2];                // the texels of the planes that are its own
        std::vector<std::array<float, 3>> colours;
    };
    struct Strip {
        int left, top;
        ChartAxis x, y;
    };
    struct Chart {
        const Image* planes[3] = {};
        const Image* native[3] = {};
        std::vector<Strip> strips;
        float scales[3][3];
        std::vector<ChartAxis> axes;
        int w, h;
        size_t binding;
        float emission = 0.f;
        bool blue_ramp = false;
        std::vector<Part> parts;  // of a chart with a stain
    };
    int side = 1024;
    struct Page {
        struct Row { int y, height, used; };
        int side;
        std::vector<Row> rows;
        std::vector<uint32_t> pixels;
        explicit Page(int s) : side(s), pixels(size_t(s) * size_t(s)) {}

        // A wide chart should not retire the remaining space of a row.
        // Narrower charts later in the height ordering can still use it.
        bool place(const Chart& chart, int& x, int& y) {
            for (auto& row : rows) {
                if (row.height < chart.h || row.used + chart.w > side) continue;
                x = row.used;
                y = row.y;
                row.used += chart.w;
                return true;
            }
            const int top = rows.empty() ? 0 : rows.back().y + rows.back().height;
            if (top + chart.h > side) return false;
            rows.push_back({top, chart.h, chart.w});
            x = 0;
            y = top;
            return true;
        }
    };
    std::filesystem::path dir_;
    int largest_ = 0;
    std::map<std::string, Image> images_;
    std::vector<Chart> charts_;

    const Image* plane(Object* obj, bool native = false) {
        const auto key = asset_name(obj);
        const auto cache = native ? key + ":0" : key;
        auto it = images_.find(cache);
        if (it == images_.end()) {
            TextureData tex;
            std::string why;
            if (!read_vita_texture((dir_ / key).string(), &tex, &why) || tex.mips.empty() || tex.srgb)
                throw std::runtime_error(key + ": expected linear lightmap " + why);
            size_t level = !native && tex.mips.size() > 1 ? 1 : 0;
            while (largest_ && level + 1 < tex.mips.size() && std::max(tex.mips[level].width, tex.mips[level].height) > largest_) ++level;
            const auto& mip = tex.mips[level];
            Image image;
            image.w = mip.width;
            image.h = mip.height;
            if (!decode_texture_mip(mip, tex.format, &image.rgba, &why))
                throw std::runtime_error(key + ": " + why);
            it = images_.emplace(cache, std::move(image)).first;
        }
        return &it->second;
    }

    static std::vector<int> islands(const vita::SceneData& scene, const vita::SceneDraw& draw) {
        // Triangles that share a place in the light UV are one piece.
        std::vector<int> root(draw.vertex_count);
        for (size_t i = 0; i < root.size(); ++i) root[i] = int(i);
        const auto find = [&](int i) { while (root[i] != i) i = root[i] = root[root[i]]; return i; };
        const auto vertex = [&](size_t i) -> const vita::SceneVertex& { return scene.vertices[draw.first_vertex + i]; };
        std::map<std::pair<uint16_t, uint16_t>, int> places;
        for (size_t i = 0; i < root.size(); ++i) {
            const auto [it, fresh] = places.try_emplace({vertex(i).u2, vertex(i).v2}, int(i));
            if (!fresh) root[find(int(i))] = find(it->second);
        }
        for (size_t i = 0; i < draw.index_count; i += 3) {
            const auto* t = &scene.indices[draw.first_index + i];
            root[find(t[1])] = find(t[0]);
            root[find(t[2])] = find(t[0]);
        }
        for (size_t i = 0; i < root.size(); ++i) root[i] = find(int(i));
        return root;
    }

    // A long thin face can lose its only column (or row) of samples when
    // the atlas is halved. Bilinear filtering then mixes in its neighbour.
    // Test in source texels, before repacking or rounding the page transform.
    void keep_strips(vita::SceneData& scene, const vita::SceneDraw& draw, const MeLightMap& lm, Chart& chart) {
        if (chart.axes.empty() || chart.axes[0].step != 1 || !lm.uv_scale[0] || !lm.uv_scale[1]) return;
        const auto& reduced = *chart.planes[0];
        // A thin triangle within a wider island has neighbours on the same surface.
        const auto root = islands(scene, draw);
        struct Extent {
            float lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
            bool keep = false;
            int strip = -1;
        };
        std::vector<Extent> spans(root.size());
        for (size_t i = 0; i < root.size(); ++i) {
            auto& box = spans[root[i]];
            const auto& v = scene.vertices[draw.first_vertex + i];
            const float uv[] = {half_to_float(v.u2), half_to_float(v.v2)};
            for (int k = 0; k < 2; ++k) {
                box.lo[k] = std::min(box.lo[k], uv[k]);
                box.hi[k] = std::max(box.hi[k], uv[k]);
            }
        }
        auto& full = chart.native;
        for (size_t j = 0; j < draw.index_count; j += 3) {
            float lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
            for (int i = 0; i < 3; ++i) {
                const auto& v = scene.vertices[draw.first_vertex + scene.indices[draw.first_index + j + i]];
                const float uv[] = {half_to_float(v.u2), half_to_float(v.v2)};
                for (int k = 0; k < 2; ++k) {
                    const float t = (uv[k] * lm.uv_scale[k] + lm.uv_bias[k]) * (k ? reduced.h : reduced.w);
                    if (!std::isfinite(t) || std::abs(t) > 4096) return;
                    lo[k] = std::min(lo[k], t);
                    hi[k] = std::max(hi[k], t);
                }
            }
            for (int k = 0; k < 2; ++k) {
                const float width = hi[k] - lo[k];
                // A line has at least two sample centres along the other axis.
                if (width <= 0 || width >= .5f ||
                    std::floor(hi[1-k] - .5f) <= std::ceil(lo[1-k] - .5f)) continue;
                const auto covered = [&](int scale) {
                    return std::ceil(lo[k] * scale - .5f) <= std::floor(hi[k] * scale - .5f);
                };
                if (covered(1) || !covered(2)) continue;
                auto& box = spans[root[scene.indices[draw.first_index + j]]];
                if (box.keep) break;
                if ((box.hi[k] - box.lo[k]) * std::abs(lm.uv_scale[k]) * (k ? reduced.h : reduced.w) >= 1) continue;
                // The other column in the 2x2 reduction belongs to a different
                // face. Preserve this strip when that column brings light above
                // white into a shadow. Measure irradiance after decoding each
                // plane with the component's scales, along the whole strip.
                if (!full[0]) {
                    for (int p = 0; p < 3; ++p) full[p] = plane(lm.planes[p], true);
                }
                for (const auto* image : full)
                    if (image->w != 2 * reduced.w || image->h != 2 * reduced.h) return;
                const int own = int(std::ceil(lo[k] * 2 - .5f));
                const int begin = int(std::ceil(lo[1-k] * 2 - .5f));
                const int end = int(std::floor(hi[1-k] * 2 - .5f)) + 1;
                if (own < 0 || own >= (k ? full[0]->h : full[0]->w) ||
                    begin < 0 || end > (k ? full[0]->w : full[0]->h)) continue;
                // Integrate over the length. Caps can share the shadow even
                // when the adjacent face is in full sun between them.
                double sum[2] = {};
                for (int at = begin; at < end; ++at) {
                    float value[2] = {};
                    for (int i = 0; i < 2; ++i) {
                        const int x = k ? at : (own ^ i), y = k ? (own ^ i) : at;
                        for (int c = 0; c < 3; ++c) {
                            uint8_t samples[3];
                            for (int p = 0; p < 3; ++p) samples[p] = full[p]->rgba[(y * full[p]->w + x) * 4 + c];
                            value[i] = std::max(value[i], directional_light(samples, lm.scales, c, false, 0));
                        }
                    }
                    sum[0] += value[0];
                    sum[1] += value[1];
                }
                const int samples = end - begin;
                if (sum[0] < samples && sum[1] > samples) box.keep = true;
            }
        }
        // Keep the original rectangle for the other islands. Copy only the
        // strips from mip zero, including both bilinear taps and a gutter.
        for (auto& box : spans) if (box.keep) {
            const auto axis = [&](int k) {
                const int size = k ? full[0]->h : full[0]->w;
                const auto texel = [&](float uv) {
                    return int(std::floor((uv * lm.uv_scale[k] + lm.uv_bias[k]) * size - .5f));
                };
                const int a = texel(box.lo[k]), b = texel(box.hi[k]);
                return ChartAxis(std::min(a,b), std::max(a,b) + 1, 1);
            };
            const auto x = axis(0), y = axis(1);
            const int right = chart.w + x.count, below = chart.h + y.count;
            if (std::max(x.count, y.count) > side || std::min(right, below) > side) continue;
            const bool beside = below > side || (right <= side &&
                right * std::max(chart.h, y.count) <= below * std::max(chart.w, x.count));
            const int left = beside ? chart.w : 0, top = beside ? 0 : chart.h;
            chart.w = std::max(chart.w, left + x.count);
            chart.h = std::max(chart.h, top + y.count);
            box.strip = int(chart.strips.size());
            chart.strips.push_back({left, top, x, y});
        }
        // The binding stays the same. Invert it for the vertices of each
        // relocated island, so the GPU reads the original texel positions.
        const auto& bind = scene.lightmaps[chart.binding];
        for (size_t i = 0; i < root.size(); ++i) {
            const int id = spans[root[i]].strip;
            if (id < 0) continue;
            const auto& strip = chart.strips[id];
            auto& v = scene.vertices[draw.first_vertex + i];
            const auto move = [&](uint16_t uv, int k, int start, const ChartAxis& axis) {
                const int size = k ? full[0]->h : full[0]->w;
                const float source = (half_to_float(uv) * lm.uv_scale[k] + lm.uv_bias[k]) * size;
                const float packed = start + source + axis.bias();
                return float_to_half((packed - bind.uv_bias[k] * side) / (bind.uv_scale[k] * side));
            };
            v.u2 = move(v.u2, 0, strip.left, strip.x);
            v.v2 = move(v.v2, 1, strip.top, strip.y);
        }
    }

public:
    explicit LightPages(const std::filesystem::path& dir) : dir_(dir) {}
    // 0: the second level, as for the chapters. A page then holds two whole planes across, with their borders; the GPU
    // reads these pages in rows, so their side is only a multiple of 8.
    void limit(int side_of_a_plane) {
        largest_ = side_of_a_plane;
        if (largest_) side = 2 * largest_ + 16;
    }

    int append(vita::SceneData& scene, const MeLightMap& lm, const std::string& name,
               size_t first_vertex) {
        return append(scene, lm, name, scene.vertices, first_vertex);
    }

    int append(vita::SceneData& scene, const MeLightMap& lm, const std::string& name,
               const vita::SceneArray<vita::SceneVertex>& vertices, size_t first_vertex, float emission = 0.f) {
        Chart chart{};
        chart.emission = emission;
        for (int p = 0; p < 3; ++p) {
            chart.planes[p] = plane(lm.planes[p]);
            if (chart.planes[p]->w != chart.planes[0]->w || chart.planes[p]->h != chart.planes[0]->h)
                throw std::runtime_error(name + ": mismatched directional pages");
            std::copy_n(lm.scales[p], 3, chart.scales[p]);
        }
        const int width = chart.planes[0]->w, height = chart.planes[0]->h;
        int lo[2] = {width, height}, hi[2] = {-1, -1};
        for (size_t i = first_vertex; i < vertices.size(); ++i) {
            const auto& v = vertices[i];
            const float uv[] = {half_to_float(v.u2), half_to_float(v.v2)};
            for (int k = 0; k < 2; ++k) {
                const float x = (uv[k] * lm.uv_scale[k] + lm.uv_bias[k]) * (k ? height : width) - .5f;
                if (!std::isfinite(x) || std::abs(x) > 4096)
                    throw std::runtime_error(name + ": invalid lightmap coordinates");
                lo[k] = std::min(lo[k], int(std::floor(x)));
                hi[k] = std::max(hi[k], int(std::floor(x)) + 1);
            }
        }
        int step = 1;
        do chart.axes = {{lo[0], hi[0], step}, {lo[1], hi[1], step}};
        while (std::max(chart.axes[0].count, chart.axes[1].count) > side && step++ < 8);
        chart.w = chart.axes[0].count;
        chart.h = chart.axes[1].count;
        if (chart.w > side || chart.h > side || chart.w < 4 || chart.h < 4)
            throw std::runtime_error(name + ": invalid lightmap footprint " + std::to_string(lo[0]) +
                "," + std::to_string(lo[1]) + " " + std::to_string(chart.w) + "x" + std::to_string(chart.h));
        chart.binding = scene.lightmaps.size();
        charts_.push_back(chart);
        vita::SceneLightmap binding;
        binding.name = name;
        binding.flags = 2;
        for (int k = 0; k < 2; ++k) {
            const float ratio = float(k ? height : width) / side / step;
            binding.uv_scale[k] = lm.uv_scale[k] * ratio;
            binding.uv_bias[k] = lm.uv_bias[k] * ratio + chart.axes[k].bias() / side;
        }
        scene.lightmaps.push_back(binding);
        return int(chart.binding);
    }

    // The light of one draw times its stain. The pieces of the surface can be far apart in the light UV, so each gets its
    // own rectangle in the chart, and the vertices of the draw, which no other draw has, take the new places. A piece has
    // the texels that the stain needs, and never fewer than the light.
    int append_stained(vita::SceneData& scene, const MeLightMap& lm, const std::string& name, const vita::SceneDraw& draw,
                       float emission, const Stain& stain) {
        Chart chart{};
        chart.emission = emission;
        for (int p = 0; p < 3; ++p) {
            chart.planes[p] = plane(lm.planes[p]);
            std::copy_n(lm.scales[p], 3, chart.scales[p]);
        }
        const int size[] = {chart.planes[0]->w, chart.planes[0]->h};
        const auto root = islands(scene, draw);
        const auto vertex = [&](size_t i) -> vita::SceneVertex& { return scene.vertices[draw.first_vertex + i]; };
        struct Piece { float low[2] = {INFINITY, INFINITY}, high[2] = {-INFINITY, -INFINITY}; Part part; };
        std::map<int, Piece> pieces;
        for (size_t i = 0; i < root.size(); ++i) {
            auto& piece = pieces[root[i]];
            const float uv[] = {half_to_float(vertex(i).u2), half_to_float(vertex(i).v2)};
            for (int k = 0; k < 2; ++k) piece.low[k] = std::min(piece.low[k], uv[k]), piece.high[k] = std::max(piece.high[k], uv[k]);
        }
        for (float share = 1;; share *= .8f) {
            if (share < .01f) throw std::runtime_error(name + ": a stain that fits no page");
            std::vector<Part*> order;
            int widest = 0;
            for (auto& [id, piece] : pieces) {
                for (int k = 0; k < 2; ++k) {
                    const float light = std::abs(lm.uv_scale[k]) * size[k], span = std::max(piece.high[k] - piece.low[k], 1e-4f);
                    const int inner = std::max(2, int(std::ceil(span * std::max(light, stain.density[k]) * share)));
                    piece.part.texels[k] = inner + 2;  // one texel of border on each side
                    piece.part.origin[k] = piece.low[k] - span / inner;
                    piece.part.extent[k] = span / inner * (inner + 2);
                }
                widest = std::max(widest, piece.part.texels[0]);
                order.push_back(&piece.part);
            }
            std::stable_sort(order.begin(), order.end(), [](const Part* a, const Part* b) { return a->texels[1] > b->texels[1]; });
            // Rows of pieces, in the width that takes the fewest texels. The level cook copies one texel more than the shader
            // reads (scene_chunk_cook.h, Chart::include): an empty one goes round the chart, or the copy takes a neighbour's.
            const auto pack = [&](int width) {
                int x = 1, y = 1, row = 0;
                for (auto* part : order) {
                    if (x + part->texels[0] > width - 1) y += row, x = 1, row = 0;
                    part->at[0] = x;
                    part->at[1] = y;
                    x += part->texels[0];
                    row = std::max(row, part->texels[1]);
                }
                return y + row + 1;
            };
            int best = 0;
            for (int width = widest + 2; width <= side; width += 4) {
                const int height = pack(width);
                if (height <= side && (!best || width * height < best * pack(best))) best = width;
            }
            if (!best) continue;
            chart.h = pack(best);
            chart.w = best;
            break;
        }
        for (auto& [id, piece] : pieces) {
            auto& part = piece.part;
            for (int k = 0; k < 2; ++k) {
                part.from[k] = (part.origin[k] * lm.uv_scale[k] + lm.uv_bias[k]) * size[k];
                part.texel[k] = part.extent[k] / part.texels[k] * lm.uv_scale[k] * size[k];
                const int a = int(std::floor((piece.low[k] * lm.uv_scale[k] + lm.uv_bias[k]) * size[k] - .5f)),
                          b = int(std::floor((piece.high[k] * lm.uv_scale[k] + lm.uv_bias[k]) * size[k] - .5f));
                part.low[k] = std::clamp(std::min(a, b), 0, size[k] - 1);
                part.high[k] = std::clamp(std::max(a, b) + 1, 0, size[k] - 1);
            }
            part.colours = stain.paint(part.texels[0], part.texels[1], part.origin, part.extent);
        }
        for (size_t i = 0; i < root.size(); ++i) {
            const auto& part = pieces.at(root[i]).part;
            auto& v = vertex(i);
            const auto moved = [&](uint16_t uv, int k) {
                const int side_of_chart = k ? chart.h : chart.w;
                return off_texel_centre(float_to_half((part.at[k] + (half_to_float(uv) - part.origin[k]) / part.extent[k] * part.texels[k]) / side_of_chart), side_of_chart);
            };
            v.u2 = moved(v.u2, 0);
            v.v2 = moved(v.v2, 1);
        }
        for (auto& [id, piece] : pieces) chart.parts.push_back(std::move(piece.part));
        chart.binding = scene.lightmaps.size();
        vita::SceneLightmap binding;
        binding.name = name;
        binding.flags = 2;
        binding.uv_scale[0] = float(chart.w) / side;
        binding.uv_scale[1] = float(chart.h) / side;
        binding.uv_bias[0] = binding.uv_bias[1] = 0;
        charts_.push_back(std::move(chart));
        scene.lightmaps.push_back(binding);
        return int(charts_.back().binding);
    }

    // E = D * amount. Add the amount to the linear irradiance, so that
    // D * (light + amount) works even in shadow. A billboard shares the
    // mesh's source chart with the frame, which must keep its own light.
    void bind_mesh(vita::SceneData& scene, const MeLightMap& lm, const std::string& name,
                   size_t first_vertex, size_t first_draw, const std::vector<float>& emission,
                   const std::map<int, Stain>& stains = {}) {
        const size_t first = charts_.size();
        for (size_t j = first_draw; j < scene.draws.size(); ++j) {
            auto& draw = scene.draws[j];
            const float amount = emission.at(draw.material_index);
            if (const auto it = stains.find(draw.material_index); it != stains.end()) {
                draw.lightmap_index = append_stained(scene, lm, name, draw, amount, it->second);
                continue;
            }
            size_t k = first;
            while (k < charts_.size() && (charts_[k].emission != amount || !charts_[k].parts.empty())) ++k;
            if (k == charts_.size()) {
                append(scene, lm, name, scene.vertices, first_vertex, amount);
            }
            draw.lightmap_index = int(charts_[k].binding);
        }
        // Make all shared bindings before changing any light UV.
        if (!largest_) for (size_t j = first_draw; j < scene.draws.size(); ++j) {
            const auto& draw = scene.draws[j];
            const size_t k = first + size_t(draw.lightmap_index) - charts_[first].binding;
            keep_strips(scene, draw, lm, charts_[k]);
        }
    }

    // The diffuse ramp supplies (R,G,1). Its partner here supplies (1,1,B)
    // from two adjacent texel centres, with a one-texel gutter on each side.
    int append_blue_ramp(vita::SceneData& scene) {
        Chart chart{};
        chart.blue_ramp = true;
        chart.w = chart.h = 4;
        chart.binding = scene.lightmaps.size();
        charts_.push_back(chart);
        auto& lm = scene.lightmaps.emplace_back();
        lm.flags = 2;
        lm.name = kVertexEmissionRamp;
        lm.uv_scale[0] = lm.uv_scale[1] = 1.f / side;
        lm.uv_bias[0] = lm.uv_bias[1] = 1.5f / side;
        return int(chart.binding);
    }

    // Of a chart with a stain, which stands beside the usual chart of the mesh. 0 for any other.
    size_t stained_bytes(size_t binding) const {
        for (const auto& c : charts_) if (c.binding == binding && !c.parts.empty()) return size_t(c.w) * c.h * 4;
        return 0;
    }

    void bake(vita::SceneData& scene, const std::filesystem::path& dst) {
        std::stable_sort(charts_.begin(), charts_.end(), [](const Chart& a, const Chart& b) {
            return a.h > b.h;
        });
        std::vector<Page> pages;
        const int base = int(scene.textures.size());
        for (const auto& chart : charts_) {
            int left = 0, top = 0;
            size_t i = 0;
            for (;; ++i) {
                if (i == pages.size()) pages.emplace_back(side);
                if (pages[i].place(chart, left, top)) break;
            }
            auto& page = pages[i];
            auto& bind = scene.lightmaps[chart.binding];
            bind.texture_index = base + int(i);
            bind.uv_bias[0] += float(left) / side;
            bind.uv_bias[1] += float(top) / side;
            if (chart.blue_ramp) {
                for (int y = 0; y < chart.h; ++y)
                    for (int x = 0; x < chart.w; ++x)
                        page.pixels[(top+y)*side+left+x] = encode_rgb9e5(1,1,x >= 2 ? 1.f : 0.f);
                continue;
            }
            const auto light = [&](int sx, int sy, float rgb[3], const Image* const* planes) {
                for (int k = 0; k < 3; ++k) {
                    uint8_t samples[3];
                    for (int p = 0; p < 3; ++p)
                        samples[p] = planes[p]->rgba[(sy * planes[0]->w + sx) * 4 + k];
                    rgb[k] = directional_light(samples, chart.scales, k, false, chart.emission);
                }
            };
            for (const auto& part : chart.parts)
                for (int y = 0; y < part.texels[1]; ++y) for (int x = 0; x < part.texels[0]; ++x) {
                    int from[2][2];
                    float share[2][2];
                    for (int k = 0; k < 2; ++k) {
                        const float place = part.from[k] + ((k ? y : x) + .5f) * part.texel[k] - .5f;
                        const int low = int(std::floor(place));
                        share[k][1] = place - low;
                        share[k][0] = 1 - share[k][1];
                        for (int i = 0; i < 2; ++i) from[k][i] = std::clamp(low + i, part.low[k], part.high[k]);
                    }
                    float rgb[3] = {};
                    for (int j = 0; j < 2; ++j) for (int i = 0; i < 2; ++i) {
                        float one[3];
                        light(from[0][i], from[1][j], one, chart.planes);
                        for (int k = 0; k < 3; ++k) rgb[k] += share[0][i] * share[1][j] * one[k];
                    }
                    const auto& colour = part.colours[size_t(y) * part.texels[0] + x];
                    page.pixels[(top + part.at[1] + y) * side + left + part.at[0] + x] =
                        encode_rgb9e5(rgb[0] * colour[0], rgb[1] * colour[1], rgb[2] * colour[2]);
                }
            if (!chart.parts.empty()) continue;
            const auto copy = [&](const ChartAxis& u, const ChartAxis& v, int dx, int dy, const Image* const* planes) {
                for (int y = 0; y < v.count; ++y) for (int x = 0; x < u.count; ++x) {
                    const int sx = u.source(x, planes[0]->w), sy = v.source(y, planes[0]->h);
                    float rgb[3];
                    light(sx, sy, rgb, planes);
                    page.pixels[(top + dy + y) * side + left + dx + x] = encode_rgb9e5(rgb[0], rgb[1], rgb[2]);
                }
            };
            copy(chart.axes[0], chart.axes[1], 0, 0, chart.planes);
            for (const auto& strip : chart.strips) copy(strip.x, strip.y, strip.left, strip.top, chart.native);
        }
        for (size_t i = 0; i < pages.size(); ++i) {
            TextureData tex;
            tex.name = "Beast-" + std::to_string(i);
            tex.width = tex.height = side;
            tex.format = TextureFormat::RGB9E5;
            auto& m = tex.mips.emplace_back();
            m.width = m.height = side;
            m.data.resize(side * side * 4);
            std::memcpy(m.data.data(), pages[i].pixels.data(), m.data.size());
            scene.textures.push_back(tex.name + ".vtex");
            std::string why;
            if (!write_vita_texture(tex, (dst / scene.textures.back()).string(), &why))
                throw std::runtime_error(why);
        }
    }
};

// ModelComponent elements often partition a single baked chart over many
// nodes. Collect the union of their UVs once, without reordering BSP draws.
struct BspLighting {
    struct Group {
        size_t node;
        vita::SceneArray<vita::SceneVertex> vertices;
        std::map<float, int> bindings;  // by emission of the material
    };
    std::vector<MeLightMap> lights;
    std::vector<Object*> receivers;
    std::vector<Group> groups;
    std::vector<int> group_of;
    std::string name;

    template<class Prepare>
    BspLighting(Linker& lk, Object* model, const BspMesh& bsp, Prepare prepare)
        : group_of(bsp.nodes, -1), name(model->path()) {
        std::string why;
        if (!read_me_bsp_lightmaps(lk, model, bsp, &lights, &why, &receivers))
            throw std::runtime_error(model->path() + ": " + why);
        for (const auto& draw : bsp.draws) {
            const auto node = size_t(draw.node);
            const auto& lm = lights.at(node);
            if (lm.type != MeLightMap::Type::Atlas) continue;
            auto same = [&](const Group& group) {
                const auto& a = lights[group.node];
                return std::equal(a.planes, a.planes + 4, lm.planes) &&
                       !std::memcmp(a.scales, lm.scales, sizeof a.scales) &&
                       !std::memcmp(a.uv_scale, lm.uv_scale, sizeof a.uv_scale) &&
                       !std::memcmp(a.uv_bias, lm.uv_bias, sizeof a.uv_bias);
            };
            auto it = std::find_if(groups.begin(), groups.end(), same);
            if (it == groups.end()) {
                groups.push_back({node, {}, {}});
                it = groups.end() - 1;
            }
            group_of[node] = int(it - groups.begin());
            for (size_t i = 0; i < draw.index_count; ++i) {
                const auto& src = bsp.vertices.at(bsp.indices.at(draw.first_index + i));
                auto& v = it->vertices.emplace_back();
                v.u2 = float_to_half(src.u2);
                v.v2 = float_to_half(src.v2);
            }
        }
        for (const auto& group : groups) prepare(lights[group.node]);
    }

    // Same rule as LightPages::bind_mesh: a chart for each emission in use.
    int binding(LightPages& pages, vita::SceneData& scene, size_t node, float emission = 0.f) {
        if (group_of.at(node) < 0) return -1;
        auto& group = groups[group_of[node]];
        auto [it, fresh] = group.bindings.try_emplace(emission, -1);
        if (fresh)
            it->second = pages.append(scene, lights[group.node], name + " BSP " + std::to_string(group.node),
                                      group.vertices, 0, emission);
        return it->second;
    }
};

}  // namespace amr::me
