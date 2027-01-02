// Four small savings of the GPU, each behind a file of its own and with the same picture: docs/engine/perf-gpu-small.md.
#pragma once
#include <cmath>
#include <cstdint>
#include "vita/post_lut.h"

namespace amr { namespace vita {
// mid_flush_off.flag: no flush right before the end of the world scene, which flushes by itself.
inline bool mid_flush_off = false;
// ME uses an 8-bit table for the plain pass by default. last_table_off.flag disables it unless uber_post is on.
inline bool last_table = false;
// open_ui.flag: the HUD and the menus with the program that throws no pixel away.
inline bool open_ui = false;
// depth_when_read.flag: the added light keeps the depth of the scene only when one of its passes reads it.
inline bool depth_when_read = false;

// A refracted frame reloads opaque depth twice. Bloom uses the stored depth whenever
// it is available. The two alpha-only sky mask draws are for frames that discard depth.
struct WorldDepth {
    bool store, sky_mask;
    static constexpr WorldDepth choose(bool scaled, bool uber, bool bloom, bool post_reads_depth, bool refract) {
        const bool store = post_reads_depth || refract;
        return {store, scaled && uber && bloom && !store};
    }
};

// The columns of PostLut::direct as the display stores them. Both columns of a level are equal, so the read between them is exact.
struct SmallTable {
    static constexpr unsigned size = PostLut::direct_size, bytes = size * 4;
    static uint32_t pixel(const PostLut::Row& row) {
        uint32_t out = 0;
        for (int k = 0; k < 4; ++k) {
            const float x = PostLut::unhalf(row[k]);
            out |= uint32_t(std::lround((x < 0 ? 0 : x > 1 ? 1 : x) * 255)) << (8 * k);
        }
        return out;
    }
    static void build(const PostLut::Row* direct, uint32_t* out) {
        for (unsigned i = 0; i < size; ++i) out[i] = pixel(direct[i]);
    }
};
}}
