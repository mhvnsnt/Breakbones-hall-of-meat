#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

#include "core/cache_hash.h"
#include "core/mesh.h"
#include "core/texture.h"
#include "vita/me_scene_material.h"
#include "vita/scene_file.h"

namespace amr::vita::chunk {
namespace fs = std::filesystem;
using Levels = std::vector<std::string>;

inline void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

struct Chunk {
    SceneData scene;
    std::vector<uint8_t> seams;
    std::set<std::string> lights;
    size_t lod_bytes = 0;
};

// A co-resident pair can come from different restore sets during prefetch.
// A vertex is pinned only when another chunk in such a pair owns its position.
// The LOD cook still locks boundaries inside the chunk itself.
inline void lock_seams(std::map<std::string, Chunk>& chunks, const std::vector<Levels>& sets) {
    std::map<std::string, size_t> ids;
    for (const auto& pair : chunks) ids.emplace(pair.first, ids.size());
    std::vector<std::vector<bool>> adjacent(ids.size(), std::vector<bool>(ids.size()));
    for (const auto& levels : sets)
        for (const auto& a : levels)
            for (const auto& b : levels)
                if (a != b) adjacent.at(ids.at(a)).at(ids.at(b)) = true;

    struct Point {
        std::array<float, 3> pos;
        size_t id;
        uint8_t* lock;
    };
    std::vector<Point> points;
    for (auto& pair : chunks) {
        auto& chunk = pair.second;
        chunk.seams.assign(chunk.scene.vertices.size(), 0);
        const size_t id = ids.at(pair.first);
        for (size_t i = 0; i < chunk.seams.size(); ++i) {
            const auto& v = chunk.scene.vertices[i];
            require(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z), "bad position");
            points.push_back({{v.x, v.y, v.z}, id, &chunk.seams[i]});
        }
    }
    std::sort(points.begin(), points.end(), [](const Point& a, const Point& b) {
        return a.pos < b.pos;
    });
    for (auto first = points.begin(); first != points.end();) {
        auto end = first + 1;
        while (end != points.end() && end->pos == first->pos) ++end;
        for (auto a = first; a != end; ++a)
            for (auto b = first; b != end; ++b)
                if (adjacent[a->id][b->id]) {
                    *a->lock = 1;
                    break;
                }
        first = end;
    }
}

// A draw of a level that comes after its zone is bound to the whole level there. In a chunk the level itself says when.
inline SceneDraw on_its_own(SceneDraw d) {
    if (!(d.flags & kSceneStandsStill)) return d;
    d.flags &= ~kSceneStandsStill;
    d.binding_index = -1;
    return d;
}

struct Extract {
    Chunk chunk;
    std::map<int, int> materials, bindings, textures, lights;

    void append(const SceneData& src, SceneDraw d) {
        auto& dst = chunk.scene;
        // Whether runner materials have an actor is a word about these materials. The rest of the zone has no say in it.
        dst.flags = (src.flags & ~kSceneRunnerActors) | (dst.flags & kSceneRunnerActors);
        auto map = [](int& id, auto& ids, auto& table, const auto& source) {
            if (id < 0) return false;
            auto [it, inserted] = ids.emplace(id, int(table.size()));
            if (inserted) table.push_back(source.at(id));
            id = it->second;
            return inserted;
        };
        const int source = d.material_index;
        if (map(d.material_index, materials, dst.materials, src.materials)) {
            const auto image = [&](int id) {
                map(id, textures, dst.textures, src.textures);
                return id;
            };
            const auto remap = [&](SceneMaterial& material) {
                material.texture_index = image(material.texture_index);
                map_water(material.surface, image);
                material.remap_emission(image);
            };
            remap(dst.materials.back());
            if (src.materials.at(size_t(source)).flags & kMaterialRunnerVision) dst.flags |= src.flags & kSceneRunnerActors;
            // No draw names the other looks of a material. They follow it, under its new slot.
            for (size_t i = size_t(source) + 1; i < src.materials.size(); ++i) {
                MeMaterialLook look;
                std::string path;
                size_t slot = 0;
                if (!look.parse(src.materials[i].name, &path, &slot) || slot != size_t(source) ||
                    path != src.materials[slot].name) continue;
                dst.materials.push_back(src.materials[i]);
                auto& added = dst.materials.back();
                added.name = look.name(path, size_t(d.material_index));
                remap(added);
            }
        }
        map(d.lightmap_index, lights, dst.lightmaps, src.lightmaps);
        map(d.binding_index, bindings, dst.bindings, src.bindings);
        auto v = src.vertices.begin() + d.first_vertex;
        auto i = src.indices.begin() + d.first_index;
        d.first_vertex = uint32_t(dst.vertices.size());
        d.first_index = uint32_t(dst.indices.size());
        dst.vertices.insert(dst.vertices.end(), v, v + d.vertex_count);
        dst.indices.insert(dst.indices.end(), i, i + d.index_count);
        dst.draws.push_back(d);
    }
};

// Copy the source bilinear footprint plus the cooker's one-texel guard.
// No resampling or quantization. Keep dimensions powers of two so moving
// a chart needs only a texel offset and an exact power-of-two scale.
struct Chart {
    size_t binding = 0, page = 0;
    int x0 = 1024, y0 = 1024, x1 = 0, y1 = 0, left = 0, top = 0;
    int width() const { return x1 - x0; }
    int height() const { return y1 - y0; }
    void include(const SceneLightmap& lm, const SceneVertex& v) {
        auto pixel = [&](float uv, int axis) {
            float p = (uv * lm.uv_scale[axis] + lm.uv_bias[axis]) * 1024 - .5f;
            require(p >= 0 && p < 1023, "invalid lightmap footprint");
            return int(std::floor(p));
        };
        const int x = pixel(half_to_float(v.u2), 0);
        const int y = pixel(half_to_float(v.v2), 1);
        x0 = std::min(x0, std::max(0, x - 1));
        y0 = std::min(y0, std::max(0, y - 1));
        x1 = std::max(x1, std::min(1024, x + 3));
        y1 = std::max(y1, std::min(1024, y + 3));
    }
};

struct Page {
    struct Row { int top, height, used; };
    std::vector<Row> rows;
    int height = 0;
    bool place(Chart& c) {
        for (auto& row : rows) {
            if (row.height < c.height() || row.used + c.width() > 1024) continue;
            c.left = row.used;
            c.top = row.top;
            row.used += c.width();
            return true;
        }
        if (height + c.height() > 1024) return false;
        rows.push_back({height, c.height(), c.width()});
        c.left = 0;
        c.top = height;
        height += c.height();
        return true;
    }
};

inline int page_height(int used) {
    int result = 1;
    while (result < used) result *= 2;
    return result;
}

inline size_t texture_rows(const std::vector<Page>& pages) {
    size_t total = 0;
    for (const auto& page : pages) total += page_height(page.height);
    return total;
}

// Charts arrive in descending height. The last page may round up to
// nearly twice its used height. Try it again in half-height pages, down
// to the tallest chart. No cut may cross a chart or its filter guard.
inline std::vector<Page> skyline_pages(std::vector<Chart>& charts, int limit) {
    std::vector<std::array<int,1024>> skyline;
    std::vector<Page> compact;
    for (auto& c : charts) {
        require(c.height() <= limit, "light chart exceeds skyline height");
        for (c.page = 0;; ++c.page) {
            if (c.page == compact.size()) {
                compact.emplace_back();
                skyline.emplace_back();
            }
            auto& line = skyline[c.page];
            // Sliding maximum of the occupied heights under this rectangle.
            int queue[1024], first = 0, end = 0;
            c.top = limit + 1 - c.height();
            for (int x = 0; x < 1024; ++x) {
                if (first < end && queue[first] <= x - c.width()) ++first;
                while (first < end && line[queue[end-1]] <= line[x]) --end;
                queue[end++] = x;
                if (x + 1 < c.width() || line[queue[first]] >= c.top) continue;
                c.left = x + 1 - c.width();
                c.top = line[queue[first]];
                if (!c.top) break;
            }
            if (c.top + c.height() > limit) continue;
            const int bottom = c.top + c.height();
            std::fill_n(line.begin() + c.left, c.width(), bottom);
            auto& used = compact[c.page].height;
            used = std::max(used, bottom);
            break;
        }
    }
    if (compact.empty()) return compact;
    const auto last = compact.size() - 1;
    const int height = page_height(compact.back().height);
    std::vector<Chart> tail;
    for (const auto& c : charts) {
        if (c.page != last) continue;
        if (c.height() > height / 2) return compact;
        tail.push_back(c);
    }
    const auto split = skyline_pages(tail, height / 2);
    if (texture_rows(split) < size_t(height)) {
        compact.pop_back();
        compact.insert(compact.end(), split.begin(), split.end());
        auto next = tail.begin();
        for (auto& c : charts) {
            if (c.page != last) continue;
            c = *next++;
            c.page += last;
        }
    }
    return compact;
}

// A tall, narrow strip raises the whole shelf even when the next charts
// could fit above a shorter neighbour. Try the same order with a skyline.
// Count the rounded texture rows, keeping the old layout on ties.
inline std::vector<Page> pack_charts(std::vector<Chart>& charts) {
    std::stable_sort(charts.begin(), charts.end(), [](const Chart& a, const Chart& b) {
        return a.height() > b.height();
    });
    std::vector<Page> pages;
    for (auto& c : charts) {
        require(c.width() > 0 && c.height() > 0 && c.width() <= 1024 && c.height() <= 1024,
                "invalid light chart dimensions");
        for (c.page = 0;; ++c.page) {
            if (c.page == pages.size()) pages.emplace_back();
            if (pages[c.page].place(c)) break;
        }
    }
    auto trial = charts;
    auto compact = skyline_pages(trial, 1024);
    if (texture_rows(compact) < texture_rows(pages)) {
        charts.swap(trial);
        pages.swap(compact);
    }
    return pages;
}

inline std::string store_page(const fs::path& out, TextureData& data) {
    const auto path = out / "chart.tmp";
    std::string why;
    if (!write_vita_texture(data, path.string(), &why)) throw std::runtime_error(why);
    Sha256Digest digest;
    uint64_t bytes;
    require(sha256_file(path.string(), &bytes, &digest), "cannot hash lightmap");
    const auto name = sha256_hex(digest) + ".vtex";
    if (fs::exists(out / name)) fs::remove(path);
    else fs::rename(path, out / name);
    return name;
}

inline void repack(Chunk& chunk, const SceneData& src, const fs::path& input,
                   const fs::path& out, std::map<int, TextureData>& images) {
    auto& scene = chunk.scene;
    std::vector<Chart> charts(scene.lightmaps.size());
    for (const auto& d : scene.draws) {
        if (d.lightmap_index < 0) continue;
        auto& chart = charts.at(d.lightmap_index);
        chart.binding = d.lightmap_index;
        const auto& lm = scene.lightmaps.at(chart.binding);
        require((lm.flags & 2) && lm.directional_texture_index < 0, "expected baked atlas");
        for (size_t i = 0; i < d.vertex_count; ++i)
            chart.include(lm, scene.vertices.at(d.first_vertex + i));
    }
    const auto pages = pack_charts(charts);
    for (size_t i = 0; i < pages.size(); ++i) {
        TextureData data;
        data.name = "Irradiance";
        data.format = TextureFormat::RGB9E5;
        auto& mip = data.mips.emplace_back();
        const int height = page_height(pages[i].height);
        data.width = mip.width = 1024;
        data.height = mip.height = height;
        mip.data.resize(height * 4096);
        for (const auto& c : charts) {
            if (c.page != i) continue;
            auto& lm = scene.lightmaps.at(c.binding);
            auto& image = images[lm.texture_index];
            if (image.mips.empty()) {
                std::string why;
                const auto file = input / src.textures.at(lm.texture_index);
                if (!read_vita_texture(file.string(), &image, &why)) throw std::runtime_error(why);
                require(image.format == data.format && image.mips.size() == 1 &&
                        image.mips[0].width == 1024 && image.mips[0].height == 1024 &&
                        image.mips[0].data.size() == 4194304, "unsupported atlas " + file.string());
            }
            for (int row = 0; row < c.height(); ++row)
                std::memcpy(&mip.data[(c.top + row) * 4096 + c.left * 4],
                            &image.mips[0].data[(c.y0 + row) * 4096 + c.x0 * 4], c.width() * 4);
            lm.texture_index = int(scene.textures.size());
            lm.uv_bias[0] += float(c.left - c.x0) / 1024;
            lm.uv_bias[1] = (lm.uv_bias[1] * 1024 + (c.top - c.y0)) / height;
            lm.uv_scale[1] *= 1024 / height;
        }
        auto name = store_page(out, data);
        chunk.lights.insert(name);
        scene.textures.push_back(name);
    }
}

struct Cost {
    size_t vertices = 0, indices = 0, textures = 0, lightmaps = 0, lod = 0;
    size_t cdram() const { return indices + textures + lightmaps; }
};

inline Cost cost(const Levels& levels, const std::map<std::string, Chunk>& chunks,
                 const std::map<std::string, size_t>& sizes) {
    Cost result;
    std::set<std::string> seen;
    for (const auto& level : levels) {
        const auto& c = chunks.at(level);
        result.vertices += c.scene.vertices.size() * sizeof(SceneVertex);
        result.indices += c.scene.indices.size() * sizeof(uint16_t);
        result.lod += c.lod_bytes;
        for (const auto& name : c.scene.textures) {
            if (!seen.insert(name).second) continue;
            auto& pool = c.lights.count(name) ? result.lightmaps : result.textures;
            pool += sizes.at(name);
        }
    }
    return result;
}

} // namespace amr::vita::chunk
