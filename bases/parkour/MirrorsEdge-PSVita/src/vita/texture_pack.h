// Optional scene texture packs. The Vita consumes preformatted GXM bytes
// and keeps an identical span across adjacent scenes. Each pack also works
// on its own (checkpoint starts and the first scene after a menu).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>

namespace amr::vita {

struct PackedTexture {
    uint32_t part = 0, offset = 0, bytes = 0, file_bytes = 0;
    uint16_t width = 0, height = 0;
    uint8_t format = 0, levels = 0, flags = 0, swizzled = 0;
};

struct TextureSpan {
    uint64_t identity = 0;
    uint32_t offset = 0, stored = 0, bytes = 0, blocks = 0;

    bool reusable(uint64_t id, size_t size) const {
        return bytes && identity == id && bytes == size;
    }
};

struct TextureBlock {
    uint64_t identity = 0;
    uint32_t stored = 0, bytes = 0;
};

struct TexturePack {
    static constexpr uint32_t kBlockBytes = 256 * 1024;
    static constexpr uint32_t kMaxBytes = 128 * 1024 * 1024;
    static constexpr uint32_t kMaxTextures = 4096;
    static constexpr unsigned kShared = 0, kLocal = 1;
    std::vector<PackedTexture> entries;
    TextureSpan spans[2]{};
    std::vector<TextureBlock> blocks;
    uint64_t names = 0;
    uint64_t index_checksum = 0;

    // Legacy scenes keep the pack with their loose files. Shared catalogs
    // use a separate pack and generation binding beside each VSC.
    static std::string scene_path(const std::string& vsc);
    bool matches_sources(const std::vector<std::string>& textures,
                         const std::unordered_map<std::string, size_t>& sizes) const;
    bool current_generation(const std::string& pack_path, const std::string& catalog) const;

    static uint64_t names_key(const std::vector<std::string>& names);
    static uint64_t key(const void* data, size_t size);
    // open() validates the index without allocating space for texture data.
    bool open(const std::string& path, std::string& error);
    bool matches(const std::vector<std::string>& textures) const;
    // The destination may be uncached video memory. It is never read back.
    // On failure discard the partial output and use the loose VTX1 path.
    bool upload(const std::string& path, unsigned part, void* dst, size_t capacity,
                const void* prefetched, size_t available, std::string& error) const;

#ifndef __vita__
    static bool write_generation(const std::string& path, uint64_t generation, uint64_t index);
    // Host-only writer. The two spans must already be in GXM layout.
    bool write(const std::string& path, const std::vector<uint8_t> (&payload)[2],
               std::string& error) const;
#endif
};

}  // namespace amr::vita
