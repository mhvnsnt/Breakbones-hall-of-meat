#pragma once

#include "vita/added_light.h"
#include "vita/post_slots.h"

namespace amr::vita {

// One owner, with the primary pictures first for rotate_surfaces(). Keep
// each table's three versions consecutive even if the whole block spills.
struct LightStorage {
    static constexpr size_t picture = size_t(kLightWidth) * kLightHeight * 4;
    static constexpr size_t small = size_t(GlowTerms::width) * GlowTerms::height * 4;
    static constexpr size_t mesh_bytes = SunHazeMesh::points * 24 + SunHazeMesh::corners * sizeof(uint16_t);
    unsigned pictures = 0;
    size_t table = 0, black = 0, direct = 0, glow = 0, mesh = 0, bytes = 0;

    static constexpr LightStorage plan(bool haze, bool glare, bool late, bool cheap, bool uber) {
        LightStorage p;
        if (!haze && !glare && !late) return p;
        // Uber can borrow picture 2 for a late effect even without haze.
        p.pictures = !glare ? 1 : haze || uber ? 3 : 2;
        p.table = p.pictures * picture;
        p.black = p.table + PostSlots::count * LightTable::bytes;
        p.bytes = p.black + 8 * 8 * 4;
        if (cheap) {
            p.direct = p.bytes;
            p.bytes += PostSlots::count * (uber ? LightTable::bytes : LightTable::direct_bytes);
            if (glare) {
                p.glow = p.bytes;
                p.bytes += small;
            }
            if (haze) {
                p.mesh = p.bytes;
                p.bytes += mesh_bytes;
            }
        }
        return p;
    }
};

constexpr size_t surface_bytes(size_t bytes, bool video) {
    const size_t alignment = video ? 256 * 1024 : 4096;
    return (bytes + alignment - 1) & ~(alignment - 1);
}

// The release uses serial LUT post at native resolution. Only the sampled
// depth moves out of user memory. The display depth stays there.
constexpr bool me_default_haze = true;
constexpr bool me_default_bloom = true;
constexpr bool me_default_cheap = true;
constexpr bool video_depth(bool haze, bool glare, bool light_post) {
    return (haze || glare) && light_post;
}
constexpr size_t depth_bytes(size_t aligned_width, size_t aligned_height) {
    return aligned_width * aligned_height * 4;  // packed S8D24
}

// A failed allocation or mapping releases its UID before the second attempt.
template<class Allocate>
bool allocate_surface(size_t bytes, bool prefer_video, Allocate allocate) {
    return !bytes || (prefer_video && allocate(bytes, true)) || allocate(bytes, false);
}

} // namespace amr::vita
