// Optional host check for the painted combat terrain. See docs/W1_SCENERY.md.
#include "core/mesh.h"
#include "vita/scene_lod.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <map>
#include <string>

int main(int argc, char** argv) {
    using namespace amr;
    if (argc != 2) {
        std::fprintf(stderr, "usage: check_w1_terrain_lods path/to/W1Combat.vsc\n");
        return 2;
    }
    vita::SceneData scene;
    vita::SceneLods lods;
    std::string error;
    if (!vita::load_scene_file(argv[1], &scene, &error) ||
        !vita::load_scene_lods(std::string(argv[1]) + ".vsl", argv[1], scene, &lods, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    auto terrain = [&](const vita::SceneDraw& draw) {
        return draw.material_index >= 0 &&
               scene.materials[size_t(draw.material_index)].name == "Chapter1_W1_VoT_05.Terrain_0";
    };

    // The W1 grid is axis-aligned. Coincident component edges must have
    // identical V coordinates, including after half-precision conversion.
    std::map<float, float> rows;
    for (const auto& d : scene.draws) {
        if (!terrain(d)) continue;
        for (uint32_t j = 0; j < d.vertex_count; ++j) {
            const auto& v = scene.vertices[d.first_vertex + j];
            const float texel = 2048.f * half_to_float(v.v);
            if (!std::isfinite(v.y) || !std::isfinite(texel)) {
                std::fprintf(stderr, "nonfinite terrain row or UV\n");
                return 1;
            }
            const auto entry = rows.emplace(v.y, texel);
            if (entry.first->second != texel) {
                std::fprintf(stderr, "conflicting terrain UVs at Y=%f\n", v.y);
                return 1;
            }
        }
    }
    if (rows.size() != 33 || rows.begin()->second != 0 || rows.rbegin()->second != 2048) {
        std::fprintf(stderr, "expected 33 terrain boundaries spanning 2048 texels\n");
        return 1;
    }
    std::printf("texels per row:");
    for (auto it = std::next(rows.begin()); it != rows.end(); ++it) {
        const float span = it->second - std::prev(it)->second;
        if (span < 32 || std::fmod(span, 4.f) != 0) {
            std::fprintf(stderr, "invalid span %f at Y=%f\n", span, it->first);
            return 1;
        }
        std::printf(" %.0f", span);
    }
    std::puts("");

    // A simplified edge can skip rows only where the interpolation still
    // agrees with every omitted boundary. Check all levels, including
    // clusters invisible in the reference cameras.
    bool ok = true;
    for (int level = 0; level < 3; ++level) {
        int triangles = 0;
        float max_error = 0;
        for (const auto& c : lods.clusters) {
            if (!terrain(scene.draws[c.draw])) continue;
            for (uint32_t j = 0; j < c.count[level]; j += 3) {
                float lo = INFINITY, hi = -INFINITY;
                for (int k = 0; k < 3; ++k) {
                    const auto& v = scene.vertices[lods.indices[c.first[level] + j + k]];
                    if (!std::isfinite(v.y) || !rows.count(v.y)) {
                        std::fprintf(stderr, "unexpected terrain row in LOD%d\n", level);
                        return 1;
                    }
                    lo = std::min(lo, v.y);
                    hi = std::max(hi, v.y);
                }
                ++triangles;
                for (auto it = rows.upper_bound(lo); it != rows.end() && it->first < hi; ++it) {
                    const float t = (it->first - lo) / (hi - lo);
                    const float interpolated = (1.f - t) * rows.at(lo) + t * rows.at(hi);
                    max_error = std::max(max_error, std::fabs(it->second - interpolated));
                }
            }
        }
        std::printf("LOD%d %d triangles, max row error %.6f texels\n", level, triangles, max_error);
        if (!triangles || max_error > 0.01f) ok = false;
    }
    return ok ? 0 : 1;
}
