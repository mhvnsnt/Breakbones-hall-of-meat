#pragma once

#include "vita/scene_lod.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>

namespace amr::vita::packing {

// Keep the old address space for window decisions. If a pair in a material
// can straddle the U16 limit, neither endpoint may change its local index.
// For every other pair the answer is constant across both entire draws.
inline std::vector<bool> window_endpoints(const std::vector<SceneDraw>& draws, const SceneLods& lod) {
    std::vector<std::set<unsigned>> groups(lod.groups.size());
    for (const auto& c : lod.clusters) groups.at(c.group).insert(c.draw);
    std::vector<bool> keep(draws.size());
    for (const auto& group : groups) {
        for (auto i = group.begin(); i != group.end(); ++i) {
            const auto& a = draws.at(*i);
            const uint64_t limit = uint64_t(a.first_vertex) + 65536;
            for (auto j = std::next(i); j != group.end(); ++j) {
                const auto& b = draws.at(*j);
                if (b.first_vertex >= limit + a.vertex_count) break;
                if (uint64_t(b.first_vertex) + b.vertex_count > limit) keep[*i] = keep[*j] = true;
            }
        }
    }
    return keep;
}

// Preserve even ties in the initial LOD0 cluster sort. Draws occupy disjoint
// ordered intervals, so only clusters within a single draw need comparison.
inline bool same_order(const SceneLods& lod, const std::vector<const SceneLodCluster*>& clusters,
                       const std::vector<uint32_t>& remap) {
    if (clusters.size() < 2) return true;
    std::map<uint32_t, uint32_t> lows;
    for (auto c : clusters) {
        uint32_t old = UINT32_MAX, now = UINT32_MAX;
        for (unsigned j = 0; j < c->count[0]; ++j) {
            const auto v = lod.indices[c->first[0]+j];
            old = std::min(old, v);
            now = std::min(now, remap.at(v));
        }
        if (lows.emplace(old, now).first->second != now) return false;
    }
    return std::adjacent_find(lows.begin(), lows.end(), [](auto a, auto b) {
        return a.second >= b.second;
    }) == lows.end();
}

// Run after simplification and UV mapping. Only the LOD lists are submitted.
// The source draws and vertices remain available for the original centroids.
inline void weld(const SceneData& scene, SceneLods& lod, std::vector<SceneDraw>& draws,
                 std::vector<SceneVertex>& vertices, std::vector<uint32_t>* mapping = nullptr) {
    draws = scene.draws;
    const auto keep = window_endpoints(draws, lod);
    std::vector<std::vector<const SceneLodCluster*>> clusters(draws.size());
    for (const auto& c : lod.clusters) clusters.at(c.draw).push_back(&c);
    std::vector<uint32_t> remap(scene.vertices.size());
    uint32_t next = 0;
    for (size_t i = 0; i < draws.size(); ++i) {
        const auto& src = scene.draws[i];
        if (src.first_vertex != next || !src.vertex_count || src.vertex_count > 65536 ||
            uint64_t(next) + src.vertex_count > remap.size())
            throw std::runtime_error("invalid weld draw interval");
        next += src.vertex_count;
        auto& dst = draws[i];
        dst.first_vertex = uint32_t(vertices.size());
        if (!keep[i]) {
            using Key = std::array<uint8_t, sizeof(SceneVertex)>;
            std::map<Key, uint32_t> unique;
            for (uint32_t j = src.first_vertex; j < next; ++j) {
                Key key;
                std::memcpy(key.data(), &scene.vertices[j], key.size());
                auto match = unique.emplace(key, uint32_t(vertices.size()));
                if (match.second) vertices.push_back(scene.vertices[j]);
                remap[j] = match.first->second;
            }
        }
        if (keep[i] || !same_order(lod, clusters[i], remap)) {
            vertices.resize(dst.first_vertex);
            for (uint32_t j = src.first_vertex; j < next; ++j) {
                remap[j] = uint32_t(vertices.size());
                vertices.push_back(scene.vertices[j]);
            }
        }
        dst.vertex_count = uint32_t(vertices.size()) - dst.first_vertex;
    }
    if (next != remap.size()) throw std::runtime_error("unowned weld vertices");
    for (auto& index : lod.indices) index = remap.at(index);
    if (mapping) *mapping = std::move(remap);
}

} // namespace amr::vita::packing
