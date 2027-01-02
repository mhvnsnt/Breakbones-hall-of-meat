#include "core/vfs.h"
#include "texture_pack.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#ifndef __vita__
#include <filesystem>
#endif
#include <memory>
#include <utility>
#include "core/cache_hash.h"
#include "core/gxm_swizzle.h"
#include "core/lz_block.h"
#include "core/texture.h"

namespace amr::vita {
namespace {

// Little-endian, fixed-width disk structures on the host and ARM.
struct Header {
    char magic[4] = {'V','T','P','1'};
    uint32_t count = 0;
    uint64_t names = 0;
    TextureSpan spans[2]{};
    uint64_t checksum = 0;
};
static_assert(sizeof(Header) == 72 && sizeof(PackedTexture) == 24 &&
              sizeof(TextureSpan) == 24 && sizeof(TextureBlock) == 16);
struct CloseFile {
    void operator()(std::FILE* f) const { std::fclose(f); }
};
using File = std::unique_ptr<std::FILE, CloseFile>;

bool fail(std::string& error, const char* message) {
    error = message;
    return false;
}

uint64_t checksum(const Header& h, const TexturePack& pack) {
    CacheHash hash;
    hash.update(&h, offsetof(Header, checksum));
    hash.update(pack.entries.data(), pack.entries.size() * sizeof(PackedTexture));
    hash.update(pack.blocks.data(), pack.blocks.size() * sizeof(TextureBlock));
    return hash.digest();
}

// VTP1 swizzled chains are contiguous. Older packs aligned every mip,
// so retain their original span lengths and offsets when loading them.
// Irregular VTX1 layouts continue to use the ordinary uploader.
bool valid(const PackedTexture& t) {
    if (t.part > 1 || !t.width || !t.height || t.width > 4096 || t.height > 4096 ||
        !t.levels || t.levels > 13 || !t.format || t.format > 8 || t.flags > 7 || (t.flags & 5) == 4 ||
        !t.file_bytes || t.file_bytes > 16 * 1024 * 1024) return false;
    int w = t.width, h = t.height;
    uint32_t tight = 0, legacy = 0;
    for (unsigned i = 0; i < t.levels; ++i) {
        const bool tiled = t.format <= 3 && gxm_pot_size((w + 3) / 4) &&
                                            gxm_pot_size((h + 3) / 4);
        if (t.swizzled != unsigned(tiled)) return false;
        const auto level = vita_texture_level_bytes(t.format, w, h);
        if (!level || level > TexturePack::kMaxBytes - tight) return false;
        tight += uint32_t(level);
        legacy += (uint32_t(level) + 15u) & ~15u;
        if (i + 1 < t.levels && w == 1 && h == 1) return false;
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
    }
    return t.bytes == legacy || (t.swizzled && t.bytes == ((tight + 15u) & ~15u));
}

bool valid_index(const TexturePack& pack, size_t file_size) {
    size_t cursor = sizeof(Header) + pack.entries.size() * sizeof(PackedTexture) +
                    pack.blocks.size() * sizeof(TextureBlock);
    std::vector<std::pair<uint32_t, uint32_t>> ranges[2];
    for (const auto& t : pack.entries) {
        if (!valid(t) || t.offset > pack.spans[t.part].bytes ||
            t.bytes > pack.spans[t.part].bytes - t.offset) return false;
        ranges[t.part].emplace_back(t.offset, t.bytes);
    }
    size_t index = 0;
    for (unsigned i = 0; i < 2; ++i) {
        const auto& span = pack.spans[i];
        if (span.offset != cursor) return false;
        std::sort(ranges[i].begin(), ranges[i].end());
        uint32_t used = 0;
        for (auto range : ranges[i]) {
            if (range.first != used) return false;
            used += range.second;
        }
        if (used != span.bytes) return false;
        uint32_t encoded = 0;
        for (uint32_t j = 0; j < span.blocks; ++j) {
            const auto& block = pack.blocks[index++];
            if (!block.stored || block.stored > block.bytes ||
                block.bytes != std::min(used, TexturePack::kBlockBytes)) return false;
            used -= block.bytes;
            encoded += block.stored;
        }
        if (used || encoded != span.stored) return false;
        cursor += encoded;
    }
    return cursor == file_size;
}

// Do not change the VTP1 wire format. The catalog stamp contains a digest
// of all ordered loose names, lengths and file hashes. Each zone binds that
// generation to its verified VTP1 index (including every block checksum).
struct Generation {
    uint64_t catalog, index;
    bool read(const std::string& path) {
        File file(amr::vfs::open_stdio(path.c_str()));
        return file && std::fread(this, sizeof *this, 1, file.get()) == 1 &&
               std::fgetc(file.get()) == EOF && !std::ferror(file.get());
    }
};
static_assert(sizeof(Generation) == 16);

}  // namespace

std::string TexturePack::scene_path(const std::string& vsc) {
    return vsc.substr(0, vsc.find_last_of("/\\") + 1) + "textures.vtp";
}

bool TexturePack::matches_sources(const std::vector<std::string>& textures,
                                  const std::unordered_map<std::string, size_t>& sizes) const {
    if (!matches(textures)) return false;
    for (size_t i = 0; i < textures.size(); ++i) {
        const auto it = sizes.find(textures[i]);
        if (it == sizes.end() || it->second != entries[i].file_bytes) return false;
    }
    return true;
}

bool TexturePack::current_generation(const std::string& path, const std::string& catalog) const {
    Generation stamp{}, zone{};
    return !entries.empty() && stamp.read(catalog + "/textures.gen") &&
           stamp.index == key(&stamp.catalog, sizeof stamp.catalog) &&
           zone.read(path + ".gen") && zone.catalog == stamp.catalog && zone.index == index_checksum;
}

#ifndef __vita__
bool TexturePack::write_generation(const std::string& path, uint64_t generation, uint64_t index) {
    Generation record{generation, index};
    const std::string tmp = path + ".tmp";
    File f(std::fopen(tmp.c_str(), "wb"));
    if (!f) return false;
    const bool written = std::fwrite(&record, sizeof record, 1, f.get()) == 1;
    const bool closed = std::fclose(f.release()) == 0;
    if (written && closed) {
        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);
        if (!ec) return true;
    }
    std::remove(tmp.c_str());
    return false;
}
#endif

uint64_t TexturePack::key(const void* data, size_t n) {
    CacheHash hash;
    if (n) hash.update(data, n);
    return hash.digest();
}

uint64_t TexturePack::names_key(const std::vector<std::string>& names) {
    CacheHash hash;
    for (const auto& name : names) hash.update(name.c_str(), name.size() + 1);
    return hash.digest();
}

bool TexturePack::matches(const std::vector<std::string>& textures) const {
    return entries.size() == textures.size() && names == names_key(textures);
}

bool TexturePack::open(const std::string& path, std::string& error) {
    *this = {};
    File f(amr::vfs::open_stdio(path.c_str()));
    if (!f) return fail(error, "no texture pack");
    if (std::fseek(f.get(), 0, SEEK_END)) return fail(error, "cannot size texture pack");
    const auto length = std::ftell(f.get());
    Header h;
    if (length <= 0 || std::fseek(f.get(), 0, SEEK_SET) ||
        std::fread(&h, sizeof h, 1, f.get()) != 1 || std::memcmp(h.magic, "VTP1", 4) ||
        !h.count || h.count > kMaxTextures || h.spans[0].bytes > kMaxBytes ||
        h.spans[1].bytes > kMaxBytes - h.spans[0].bytes)
        return fail(error, "invalid texture pack header");
    TexturePack result;
    result.names = h.names;
    result.index_checksum = h.checksum;
    result.entries.resize(h.count);
    uint32_t n = 0;
    for (unsigned i = 0; i < 2; ++i) {
        const auto& span = h.spans[i];
        if (span.blocks != (span.bytes + kBlockBytes - 1) / kBlockBytes)
            return fail(error, "invalid texture pack block count");
        result.spans[i] = span;
        n += span.blocks;
    }
    result.blocks.resize(n);
    if (!n || std::fread(result.entries.data(), sizeof(PackedTexture), h.count, f.get()) != h.count ||
        std::fread(result.blocks.data(), sizeof(TextureBlock), n, f.get()) != n ||
        checksum(h, result) != h.checksum || !valid_index(result, size_t(length)))
        return fail(error, "invalid texture pack index");
    *this = std::move(result);
    return true;
}

bool TexturePack::upload(const std::string& path, unsigned part, void* dst, size_t capacity,
                         const void* prefetched, size_t available, std::string& error) const {
    if (part > 1 || entries.empty()) return fail(error, "invalid texture span");
    const auto& span = spans[part];
    if (!span.bytes) return true;
    if (!dst || capacity < span.bytes) return fail(error, "small texture arena");
    auto* out = static_cast<uint8_t*>(dst);
    auto* src = static_cast<const uint8_t*>(prefetched);
    File f(nullptr);
    std::vector<uint8_t> disk, scratch;
    if (!src) {
        f.reset(amr::vfs::open_stdio(path.c_str()));
        if (!f || std::fseek(f.get(), long(span.offset), SEEK_SET))
            return fail(error, "cannot open texture span");
        disk.resize(kBlockBytes);
    } else if (available != span.stored) {
        return fail(error, "short texture prefetch");
    }
    const size_t first = part ? spans[0].blocks : 0;
    for (size_t i = first; i < first + span.blocks; ++i) {
        const auto& b = blocks[i];
        const uint8_t* input = src;
        if (src) {
            src += b.stored;
        } else {
            if (std::fread(disk.data(), 1, b.stored, f.get()) != b.stored)
                return fail(error, "truncated texture block");
            input = disk.data();
        }
        if (key(input, b.stored) != b.identity) return fail(error, "corrupt texture block");
        if (b.stored != b.bytes) {
            scratch.resize(kBlockBytes);
            if (!lz4_block_decode(input, b.stored, scratch.data(), b.bytes))
                return fail(error, "invalid texture block");
            input = scratch.data();
        }
        std::memcpy(out, input, b.bytes);
        out += b.bytes;
    }
    return true;
}

#ifndef __vita__
bool TexturePack::write(const std::string& path, const std::vector<uint8_t> (&payload)[2],
                        std::string& error) const {
    if (entries.empty() || entries.size() > kMaxTextures ||
        payload[0].size() > kMaxBytes || payload[1].size() > kMaxBytes - payload[0].size())
        return fail(error, "scene exceeds the texture budget");
    Header h;
    h.names = names;
    h.count = uint32_t(entries.size());
    TexturePack result;
    result.entries = entries;
    std::vector<uint8_t> packed, temp;
    for (unsigned i = 0; i < 2; ++i) {
        const auto& data = payload[i];
        auto& span = h.spans[i];
        span.bytes = uint32_t(data.size());
        span.identity = key(data.data(), data.size());
        for (size_t pos = 0; pos < data.size(); pos += kBlockBytes) {
            const size_t n = std::min<size_t>(kBlockBytes, data.size() - pos);
            const uint8_t* src = data.data() + pos;
            if (!lz4_block_encode(src, n, &temp)) return fail(error, "texture compression failed");
            const size_t stored = std::min(n, temp.size());
            if (stored < n) src = temp.data();
            result.blocks.push_back({key(src, stored), uint32_t(stored), uint32_t(n)});
            packed.insert(packed.end(), src, src + stored);
            span.stored += uint32_t(stored);
            ++span.blocks;
        }
    }
    const size_t begin = sizeof h + entries.size() * sizeof(PackedTexture) +
                         result.blocks.size() * sizeof(TextureBlock);
    h.spans[0].offset = uint32_t(begin);
    h.spans[1].offset = uint32_t(begin) + h.spans[0].stored;
    result.spans[0] = h.spans[0];
    result.spans[1] = h.spans[1];
    if (!valid_index(result, begin + packed.size()))
        return fail(error, "invalid scene texture layout");
    h.checksum = checksum(h, result);
    File f(std::fopen(path.c_str(), "wb"));
    if (!f || std::fwrite(&h, sizeof h, 1, f.get()) != 1 ||
        std::fwrite(entries.data(), sizeof(PackedTexture), entries.size(), f.get()) != entries.size() ||
        std::fwrite(result.blocks.data(), sizeof(TextureBlock), result.blocks.size(), f.get()) != result.blocks.size() ||
        std::fwrite(packed.data(), 1, packed.size(), f.get()) != packed.size() ||
        std::fclose(f.release()) != 0) return fail(error, "cannot write texture pack");
    return true;
}
#endif

}  // namespace amr::vita
