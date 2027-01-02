#pragma once
#include "core/gxm_swizzle.h"
#include "core/texture.h"
#include "vita/texture_pack.h"
#include <algorithm>
#include <filesystem>
#include <stdexcept>

namespace amr::vita::packing {
namespace fs = std::filesystem;
struct Image {
    PackedTexture texture;
    std::vector<uint8_t> bytes;
    bool same(const Image& other) const {
        const auto& a = texture;
        const auto& b = other.texture;
        return a.width == b.width && a.height == b.height && a.levels == b.levels &&
               a.format == b.format && a.swizzled == b.swizzled && a.flags == b.flags &&
               bytes == other.bytes;
    }
};

// VTP and VLP align image starts to 16 bytes. Swizzled mips are contiguous
// within an image. LevelPack preserves the legacy per-mip padding.
enum class Layout { LevelPack, Vtp };

inline Image prepare(const fs::path& path, Layout layout = Layout::LevelPack) {
    std::string why;
    TextureData data;
    VitaTextureChain chain;
    if (!scan_vita_texture_chain(path.string(), &chain, &why) ||
        !read_vita_texture(path.string(), &data, &why) ||
        data.mips.empty() || data.mips.size() != chain.levels.size())
        throw std::runtime_error(path.string() + " bad VTX1 " + why);
    Image result;
    auto& t = result.texture;
    t.format = chain.format;
    t.flags = chain.flags;
    t.file_bytes = uint32_t(chain.file_bytes);
    t.width = uint16_t(data.mips.front().width);
    t.height = uint16_t(data.mips.front().height);
    const bool chain_upload = vita_texture_scene_chain(chain, true) ||
                              t.format == uint8_t(TextureFormat::RGB9E5);
    t.levels = uint8_t(chain_upload ? data.mips.size() : 1);
    t.swizzled = t.format <= 3 && gxm_pot_size((t.width + 3) / 4) &&
                                  gxm_pot_size((t.height + 3) / 4);
    std::vector<uint8_t> tiled;
    for (unsigned i = 0; i < t.levels; ++i) {
        const auto& m = data.mips[i];
        // DXT containers can describe the 2x2 and 1x1 tail as complete
        // 4x4 blocks. The physical block grid must still match exactly.
        auto fits = [&](int actual, int expected) {
            return actual == std::max(1, expected) || (t.format <= 3 && expected < 4 && actual == 4);
        };
        if (!fits(m.width, t.width >> i) || !fits(m.height, t.height >> i) ||
            m.data.size() != vita_texture_level_bytes(t.format, m.width, m.height))
            throw std::runtime_error(path.string() + " invalid mip " + std::to_string(i));
        if (t.swizzled && !gxm_swizzle_mip(m.data.data(), m.data.size(), (m.width + 3) / 4,
                                           (m.height + 3) / 4, t.format == 1 ? 8 : 16, &tiled, &why))
            throw std::runtime_error(path.string() + " " + why);
        const auto& src = t.swizzled ? tiled : m.data;
        result.bytes.insert(result.bytes.end(), src.begin(), src.end());
        if (i + 1 == t.levels || !t.swizzled || layout == Layout::LevelPack)
            result.bytes.resize((result.bytes.size() + 15) & ~size_t(15), 0);
    }
    t.bytes = uint32_t(result.bytes.size());
    return result;
}

} // namespace amr::vita::packing
