#pragma once

#include "vita/second_view.h"

namespace amr::vita {

// Count the uploaded draws, including disjoint ranges in a shared index buffer.
// The streaming path opens before the first level arrives and has no fixed draws.
inline size_t mirror_index_capacity(const std::vector<SceneDraw>& draws) {
    uint64_t whole = 0;
    for (const auto& draw : draws) {
        whole += draw.index_count;
    }
    return mirror_index_capacity(whole > UINT32_MAX ? 0u : size_t(whole));
}

} // namespace amr::vita
