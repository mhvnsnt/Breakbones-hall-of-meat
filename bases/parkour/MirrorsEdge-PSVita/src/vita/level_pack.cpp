#include "core/vfs.h"
#include "vita/level_pack.h"
#include "core/cache_hash.h"
#include "core/texture.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>

namespace amr::vita::levels {

uint64_t Directory::checksum() const {
    CacheHash hash;
    hash.update(&header, offsetof(Header, checksum));
    hash.update(levels.data(), levels.size() * sizeof(Level));
    hash.update(images.data(), images.size() * sizeof(Image));
    hash.update(refs.data(), refs.size() * sizeof(uint32_t));
    if (!sources.empty()) {
        const auto count = uint32_t(sources.size());
        hash.update(&count, sizeof count);
        hash.update(sources.data(), count*sizeof(Sha256Digest));
    }
    return hash.digest();
}

bool Directory::open(const std::string& path, std::string& error) {
    auto close = [](FILE* f) { std::fclose(f); };
    std::unique_ptr<FILE, decltype(close)> f(amr::vfs::open_stdio(path.c_str()), close);
    if (!f || std::fread(&header, sizeof header, 1, f.get()) != 1 ||
        header.magic != Header{}.magic || (header.version != '1' && header.version != '2' && header.version != '3') ||
        !header.levels || header.levels > 4096 ||
        header.images > 16384 || header.refs > 262144 || header.bytes > INT32_MAX ||
        std::fseek(f.get(), 0, SEEK_END) || std::ftell(f.get()) != long(header.bytes) ||
        std::fseek(f.get(), sizeof header, SEEK_SET)) {
        error = "invalid level pack " + path;
        return false;
    }
    auto read = [&](auto& a, size_t count) {
        a.resize(count);
        return !count || std::fread(a.data(), sizeof(a[0]), count, f.get()) == count;
    };
    sources.clear();
    uint32_t zones = 0;
    if (!read(levels, header.levels) || !read(images, header.images) || !read(refs, header.refs) ||
        (header.version == '3' && (std::fread(&zones, 4, 1, f.get()) != 1 ||
                                   !zones || zones > 256 || !read(sources, zones))) ||
        header.checksum != checksum()) {
        error = "bad level directory";
        return false;
    }
    return validate(error);
}

bool Directory::matches(const std::string& stage, const std::string& map, size_t zones,
                        std::string& error, bool full) const {
    if (sources.empty() || sources.size() != zones) {
        error = "level pack requires matching VLP3 cook";
        return false;
    }
    for (size_t i = 0; i < zones; ++i) {
        const std::string zone = stage + "/E" + std::to_string(i);
        const auto vsc = zone + "/scene/" + map + ".vsc";
        auto read = [](const std::string& path, void* data, size_t bytes) {
            FILE* f = amr::vfs::open_stdio(path.c_str());
            if (!f) return false;
            const bool ok = !bytes || std::fread(data, 1, bytes, f) == bytes;
            std::fclose(f);
            return ok;
        };
        // A partial install can omit an entire restore. Compare the source
        // hash in the shipped VSL at boot. Qualification also hashes the VSC.
        const bool present = read(vsc, nullptr, 0);
        if (i && !present && !read(zone + "/zone.levels", nullptr, 0) &&
            !read(vsc + ".vsl", nullptr, 0)) continue;
        uint8_t sidecar[56];
        uint64_t bytes;
        Sha256Digest actual;
        if (!present || !read(vsc + ".vsl", sidecar, sizeof sidecar) ||
            (std::memcmp(sidecar, "VSL1\1\0\0\0", 8) && std::memcmp(sidecar, "VSL2\2\0\0\0", 8)) ||
            std::memcmp(sidecar+8, sources[i].data(), sources[i].size()) ||
            (full && (!sha256_file(vsc, &bytes, &actual) || actual != sources[i]))) {
            error = "level pack cook mismatch at " + vsc;
            return false;
        }
    }
    error.clear();
    return true;
}

bool Directory::validate(std::string& error) const {
    error = "invalid level spans";
    for (auto bytes : header.capacity) if (bytes > 128 * MiB) return false;
    const auto table = sizeof(Header) + levels.size()*sizeof(Level) +
                       images.size()*sizeof(Image) + refs.size()*4 + source_bytes();
    auto valid = [&](Span s, unsigned pool, size_t align) {
        if (!s.bytes || s.start % align) return false;
        if (pool < PoolCount && uint64_t(s.start) + s.bytes > header.capacity[pool]) return false;
        return pool == Index || (s.file >= table && uint64_t(s.file) + s.bytes <= header.bytes);
    };
    std::set<std::string> seen;
    for (const auto& l : levels) {
        if (!l.name[0] || l.name[95] || !seen.insert(l.name).second ||
            uint64_t(l.first) + l.count > refs.size()) return false;
        if (!l.vertices.bytes) {
            if (l.indices.bytes || l.lod.bytes || l.metadata.bytes || l.count) return false;
            continue;
        }
        if (!valid(l.vertices, Vertex, 192) || l.vertices.bytes % 24 ||
            !valid(l.indices, Index, 16) || l.indices.bytes % 6 ||
            !valid(l.lod, Lod, 4) || lod_bytes(l, header.version) != l.lod.bytes ||
            (l.lod.start < lod_split && l.lod.end() > lod_split) ||
            !valid(l.metadata, PoolCount, 1) || l.metadata.bytes > 8 * MiB) return false;
    }
    for (auto i : refs) if (i >= images.size()) return false;
    for (const auto& image : images) {
        const auto& d = image.desc;
        if (!valid(image.span, image.light ? Light : Texture, 16) ||
            image.span.bytes != d.bytes || !d.width || !d.height || !d.levels || d.levels > 16 ||
            d.format < 1 || d.format > 8 || d.width > 4096 || d.height > 4096 ||
            (image.light && image.span.start/page_size != (image.span.end()-1)/page_size)) return false;
        uint64_t tight = 0, legacy = 0;
        for (unsigned i = 0; i < d.levels; ++i) {
            auto n = vita_texture_level_bytes(d.format, std::max(1, d.width >> i), std::max(1, d.height >> i));
            if (!n) return false;
            tight += n;
            legacy += (n + 15) & ~size_t(15);
        }
        // g29/g30 padded each mip. Keep their original spans on read.
        const bool tiled = d.swizzled == 1 && d.format <= 3;
        if (d.bytes != legacy && !(tiled && d.bytes == ((tight + 15) & ~uint64_t(15)))) return false;
    }
    error.clear();
    return true;
}

} // namespace amr::vita::levels
