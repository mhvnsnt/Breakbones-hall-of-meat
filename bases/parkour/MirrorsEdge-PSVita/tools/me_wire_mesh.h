// The panels of a wire mesh. The PC blends them, and the renderer sorts blended draws one by one without ever
// joining them. The panels of one straight fence touch and lie in one plane, so no other pane is between them:
// they can share a draw.
#pragma once
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>
#include "me_strip_door.h"
#include "vita/scene_file.h"

namespace amr::me::wire {

using strip::Box;

// True when both panels stand in one plane and touch.
inline bool one_fence(const Box& a, const Box& b) {
    constexpr float gap = 8;  // a post
    const auto thin = [](const Box& box) {
        const float d[3] = {box.hi.x - box.lo.x, box.hi.y - box.lo.y, box.hi.z - box.lo.z};
        return int(std::min_element(d, d + 3) - d);
    };
    const int k = thin(a);
    if (k != thin(b)) return false;
    const float alo[3] = {a.lo.x, a.lo.y, a.lo.z}, ahi[3] = {a.hi.x, a.hi.y, a.hi.z};
    const float blo[3] = {b.lo.x, b.lo.y, b.lo.z}, bhi[3] = {b.hi.x, b.hi.y, b.hi.z};
    if (std::abs(alo[k] + ahi[k] - blo[k] - bhi[k]) > 2 * gap) return false;
    for (int j = 0; j < 3; ++j)
        if (alo[j] > bhi[j] + gap || blo[j] > ahi[j] + gap) return false;
    return true;
}

// The panels of each fence. `alike(i, k)` tells whether two panels can share a draw at all.
template<class Alike>
std::vector<std::vector<size_t>> fences(const std::vector<Box>& panels, Alike alike) {
    std::vector<std::vector<size_t>> out;
    for (size_t i = 0; i < panels.size(); ++i) {
        std::vector<size_t> fence{i};
        const auto end = std::remove_if(out.begin(), out.end(), [&](const auto& other) {
            const bool joins = std::any_of(other.begin(), other.end(),
                                           [&](size_t k) { return alike(i, k) && one_fence(panels[i], panels[k]); });
            if (joins) fence.insert(fence.end(), other.begin(), other.end());
            return joins;
        });
        out.erase(end, out.end());
        std::sort(fence.begin(), fence.end());
        out.push_back(std::move(fence));
    }
    std::sort(out.begin(), out.end());
    return out;
}

// Append the last draw to the one before it.
inline void join_last_draw(vita::SceneData& scene) {
    if (scene.draws.size() < 2) throw std::logic_error("no draw to join");
    const auto last = scene.draws.back();
    auto& draw = scene.draws[scene.draws.size() - 2];
    if (last.material_index != draw.material_index || last.flags != draw.flags ||
        last.lightmap_index != draw.lightmap_index || last.binding_index != draw.binding_index ||
        last.first_vertex != draw.first_vertex + draw.vertex_count ||
        last.first_index != draw.first_index + draw.index_count || draw.vertex_count + last.vertex_count > 65535)
        throw std::runtime_error("the panels of a fence cannot share a draw");
    for (uint32_t j = 0; j < last.index_count; ++j) {
        auto& index = scene.indices[last.first_index + j];
        index = uint16_t(index + draw.vertex_count);
    }
    draw.vertex_count += last.vertex_count;
    draw.index_count += last.index_count;
    scene.draws.pop_back();
}

}  // namespace amr::me::wire
