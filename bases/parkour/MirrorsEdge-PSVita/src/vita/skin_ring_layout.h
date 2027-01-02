#pragma once

#include <cstddef>
#include <vector>

#include "vita/alice_file.h"

namespace amr::vita {

// The secondary slot packs streams in primary-slot order: body, outfit,
// NPCs. Empty streams keep their index but consume no bytes.
struct SkinRingLayout {
    std::vector<size_t> offsets;
    size_t bytes = 0;
};

inline SkinRingLayout layout_skin_ring(const std::vector<size_t>& counts) {
    SkinRingLayout result;
    result.offsets.reserve(counts.size());
    for (size_t count : counts) {
        result.offsets.push_back(result.bytes);
        result.bytes += (count * sizeof(AliceDrawVertex) + 15) & ~size_t{15};
    }
    return result;
}

} // namespace amr::vita
