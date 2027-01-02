#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/cache_hash.h"
#include "vita/texture_pack.h"

namespace amr::vita::levels {

// VLP1 uses absolute indices and VLP2 uses draw-relative indices.
// VLP3 adds source digests and keeps original U16 windows over welded draws.
// Offsets in memory can alias only across mutually exclusive resident sets.
constexpr uint32_t MiB = 1024 * 1024;
constexpr uint32_t lod_split = 21 * MiB;
constexpr uint32_t page_size = 4 * MiB;
enum Pool : unsigned { Vertex, Index, Texture, Light, Lod, PoolCount };
struct Span {
    uint32_t start = 0, bytes = 0, file = 0;
    uint32_t end() const { return start + bytes; }
};
struct Image {
    Span span;
    PackedTexture desc;
    uint32_t light = 0;
};
struct Level {
    char name[96]{};
    Span vertices, indices, lod, metadata;
    uint32_t groups = 0, clusters = 0, words = 0;
    uint32_t first = 0, count = 0;
    uint32_t reserved = 0;  // Former padding, included in the directory hash and written to disk.
    uint64_t checksum = 0;
};
struct Header {
    std::array<char, 3> magic{'V', 'L', 'P'};
    char version = '2';
    uint32_t bytes = 0;
    uint32_t capacity[PoolCount]{};
    uint32_t levels = 0, images = 0, refs = 0;
    uint64_t checksum = 0;
};
static_assert(sizeof(Span) == 12 && sizeof(Image) == 40 && sizeof(Level) == 176 &&
              offsetof(Level, checksum) == 168 && sizeof(Header) == 48, "VLP1 disk layout");
struct Directory {
    Header header;
    std::vector<Level> levels;
    std::vector<Image> images;
    std::vector<uint32_t> refs;
    std::vector<Sha256Digest> sources;
    bool has_srgb() const {
        for (const auto& image : images)
            if ((image.desc.flags & 5) == 5) return true;
        return false;
    }
    size_t source_bytes() const { return sources.empty() ? 0 : 4 + sources.size()*sizeof(Sha256Digest); }
    bool matches(const std::string& stage, const std::string& map, size_t zones,
                 std::string& error, bool full = false) const;
    uint64_t checksum() const;
    bool open(const std::string& path, std::string& error);
    bool validate(std::string& error) const;
};

// Boot can still choose the zone renderer before committing either allocation.
inline bool use_level_pack(const std::string& path, const std::string& stage, const std::string& map,
                           size_t zones, std::string& error) {
    Directory dir;
    return dir.open(path, error) && dir.matches(stage, map, zones, error);
}

// Each LOD payload starts with four byte aligned groups, clusters and indices,
// then a byte per exact group. No pointers or padding on disk.
inline uint64_t lod_bytes(const Level& l, char version) {
    return 5ull * l.groups + 72ull * l.clusters + (version == '1' ? 4ull : 2ull) * l.words;
}

} // namespace amr::vita::levels
