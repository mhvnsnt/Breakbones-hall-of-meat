#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace amr::vita {

struct SceneDrawOrder { uint64_t key; uint32_t index; int32_t mover; };
struct SceneBlendOrder { float distance; uint32_t index; int32_t mover; };

// The fixed-scene qualification pass ranks only the draws surviving the frustum.
// Both arrays have their maximum size at upload, even if the first view is empty.
struct QualificationOrder {
    std::vector<unsigned char> keep;
    std::vector<std::pair<float, size_t>> ranked;

    void prepare(size_t draws) {
        keep.resize(draws);
        ranked.resize(draws);
    }

    template<class Distance>
    void select(int percent, Distance visible_distance) {
        size_t count = 0;
        for (size_t i = 0; i < keep.size(); ++i) {
            float distance = 0;
            keep[i] = visible_distance(i, distance);
            if (keep[i]) ranked[count++] = {distance, i};
        }
        std::sort(ranked.begin(), ranked.begin() + count);
        const size_t limit = (count * size_t(percent) + 99) / 100;
        for (size_t i = limit; i < count; ++i) keep[ranked[i].second] = 0;
    }
};

// Both views append in ascending draw index, then ascending wearer. Break
// state ties in that same order without stable_sort's temporary buffer.
inline void sort_world_draws(std::vector<SceneDrawOrder>& draws) {
    std::sort(draws.begin(), draws.end(), [](const SceneDrawOrder& a, const SceneDrawOrder& b) {
        if (a.key != b.key) return a.key < b.key;
        return a.index != b.index ? a.index < b.index : a.mover < b.mover;
    });
}

inline void sort_world_draws(std::vector<SceneBlendOrder>& draws) {
    std::sort(draws.begin(), draws.end(), [](const SceneBlendOrder& a, const SceneBlendOrder& b) {
        if (a.distance != b.distance) return a.distance > b.distance;
        return a.index != b.index ? a.index < b.index : a.mover < b.mover;
    });
}

} // namespace amr::vita
