#include "core/vfs.h"
#include "native_retention.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>

#include "animtree.h"
#include "cache_hash.h"
#include "collision.h"
#include "collision_revision.h"
#include "linker.h"
#include "mesh.h"
#include "package.h"

namespace amr {
namespace {

constexpr char kMagic[] = "NRM1";
constexpr uint32_t kVersion = 2;
constexpr size_t kMaxImage = 1024 * 1024;
constexpr size_t kRevisionSize = 64;
constexpr size_t kHashSize = 32;

const char* class_name(RetainedKind kind) {
    switch (kind) {
        case RetainedKind::Sequence: return "AnimSequence";
        case RetainedKind::SkeletalMesh: return "SkeletalMesh";
        case RetainedKind::BreakableMesh: return "StaticMesh";
        case RetainedKind::Terrain: return "Terrain";
    }
    return nullptr;
}

bool package_name(const std::string& name) {
    return !name.empty() && name.find_first_not_of(
               "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos;
}

} // namespace

// The pack-id stamp: 64 lowercase hex digits and a newline. Empty when the file
// is absent or malformed, which means no cooked cache can be identified (the
// loader and the collision builder then take their fallback paths).
std::string read_pack_stamp(const std::string& path) {
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) return std::string();
    char buf[66];
    const size_t got = std::fread(buf, 1, sizeof buf, f);
    std::fclose(f);
    if (got != 65 || buf[64] != '\n') return std::string();
    const std::string id(buf, 64);
    if (id.find_first_not_of("0123456789abcdef") != std::string::npos) return std::string();
    return id;
}

NativeRetention::Open NativeRetention::open(const std::string& path,
                                            const std::string& expected_level,
                                            std::string& error) {
    auto fail = [&](const char* reason) {
        error = "native retention " + path + ": " + reason;
        return Open::Invalid;
    };
    error.clear();
    *this = {};
    std::unique_ptr<std::FILE, decltype(&std::fclose)> f(amr::vfs::open_stdio(path.c_str()), std::fclose);
    if (!f) return errno == ENOENT ? Open::Missing : fail("cannot open");
    if (std::fseek(f.get(), 0, SEEK_END)) return fail("cannot seek");
    const auto length = std::ftell(f.get());
    if (length < long(8 + kRevisionSize + kHashSize) || length > long(kMaxImage) ||
        std::fseek(f.get(), 0, SEEK_SET)) return fail("invalid image size");
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    if (std::fread(bytes.data(), 1, bytes.size(), f.get()) != bytes.size())
        return fail("truncated read");
    Sha256 hash;
    hash.update(bytes.data(), bytes.size() - kHashSize);
    const auto digest = hash.digest();
    if (std::memcmp(bytes.data() + bytes.size() - kHashSize, digest.data(), digest.size()))
        return fail("checksum mismatch");
    Reader r(bytes.data(), bytes.size() - kHashSize, false); // little endian
    auto take = [&](size_t n) -> const uint8_t* {
        if (!r.ok() || n > r.remaining()) { r.fail(); return nullptr; }
        const auto* p = r.here();
        r.skip(n);
        return p;
    };
    const auto* magic = take(4);
    if (!magic || std::memcmp(magic, kMagic, 4) || r.u32() != kVersion)
        return fail("unknown format or version");
    const auto* revision = take(kRevisionSize);
    if (!revision || !sealed_stream_retention_revision(
            std::string_view(reinterpret_cast<const char*>(revision), kRevisionSize)))
        return fail("core revision mismatch");
    auto read_name = [&]() {
        const auto n = r.u8();
        const auto* p = take(n);
        return p ? std::string(reinterpret_cast<const char*>(p), n) : std::string{};
    };
    NativeRetention parsed;
    parsed.level = read_name();
    if (parsed.level != expected_level || !package_name(parsed.level))
        return fail("persistent level mismatch");
    r.bytes(parsed.config_digest.data(), parsed.config_digest.size());
    const auto* pack = take(64);
    if (!pack) return fail("missing pack identity");
    parsed.pack_id.assign(reinterpret_cast<const char*>(pack), 64);
    if (parsed.pack_id.find_first_not_of("0123456789abcdef") != std::string::npos)
        return fail("invalid pack identity");
    const auto count = r.u32();
    if (!count || count > 512) return fail("invalid package count");
    std::string last;
    for (uint32_t i = 0; i < count; ++i) {
        auto name = read_name();
        if (!package_name(name) || name <= last) return fail("invalid package order");
        last = name;
        auto& p = parsed.packages[name];
        p.size = r.u64();
        const auto* guid = take(p.guid.size());
        if (!guid) return fail("truncated package identity");
        std::memcpy(p.guid.data(), guid, p.guid.size());
        p.exports = r.u32();
        const auto rows = r.u32();
        if (rows > p.exports || rows > r.remaining() / 5) return fail("invalid export count");
        p.rows.reserve(rows);
        for (uint32_t j = 0; j < rows; ++j) {
            const auto index = r.u32();
            const auto kind = static_cast<RetainedKind>(r.u8());
            if (!class_name(kind) || index >= p.exports || (j && index <= p.rows.back().index))
                return fail("invalid export row");
            p.rows.push_back({index, kind});
        }
    }
    if (!r.ok() || r.remaining() || !parsed.packages.count(parsed.level))
        return fail("incomplete or trailing data");
    *this = std::move(parsed);
    return Open::Ready;
}

bool NativeRetention::validate(const Package& package, std::string& error) const {
    const auto found = packages.find(package.name());
    if (found == packages.end() || found->second.size != package.file_size() ||
        found->second.guid != package.summary().guid ||
        found->second.exports != package.exports().size()) {
        error = "native retention " + level + ": unexpected package identity " + package.name();
        return false;
    }
    for (const auto& row : found->second.rows) {
        const auto& e = package.exports()[row.index];
        if (package.index_name(e.class_index) != names().make(class_name(row.kind)) ||
            (e.object_flags & RF_ClassDefaultObject) || e.serial_size <= 0) {
            error = "native retention " + level + ": wrong native export in " + package.name() +
                    ":" + std::to_string(row.index + 1);
            return false;
        }
    }
    return true;
}

void NativeRetention::stage(Linker& linker, const Package& package) const {
    // Runtime traces also use ordinary StaticMesh exports, not just meshes
    // selected by the manifest for breakable collision. Retain their compact
    // package-local references while the package bytes are still available.
    const auto static_mesh = names().find("StaticMesh");
    for (size_t i = 0; i < package.exports().size(); ++i) {
        const auto& entry = package.exports()[i];
        if (entry.serial_size > 0 && !(entry.object_flags & RF_ClassDefaultObject) &&
            static_mesh != UINT32_MAX && package.index_name(entry.class_index).index == static_mesh)
            retain_static_mesh_trace_data(linker.resolve(&package, int32_t(i + 1)));
    }
    std::vector<Object*> animation;
    for (const auto& row : packages.at(package.name()).rows) {
        auto* o = linker.resolve(&package, int32_t(row.index + 1));
        if (!o) {
            // A cook may not select an export omitted by a different image.
            package.report_native_export_error(row.index, "manifest export did not link");
            continue;
        }
        switch (row.kind) {
            case RetainedKind::Sequence:
            case RetainedKind::SkeletalMesh:
                animation.push_back(o);
                break;
            case RetainedKind::BreakableMesh:
                prepare_retained_collision_mesh(linker, o);
                break;
            case RetainedKind::Terrain:
                (void)terrain_alpha_maps(o);
                break;
        }
    }
    animtree_retain_native_assets(linker, animation, level, true);
}

#ifndef __vita__
std::vector<uint8_t> encode_native_retention(const NativeRetention& manifest) {
    std::vector<uint8_t> out(kMagic, kMagic + 4);
    auto uint_le = [&](uint64_t n, unsigned count) {
        for (unsigned i = 0; i < count; ++i) out.push_back(uint8_t(n >> (8 * i)));
    };
    auto text = [&](const std::string& s) {
        if (s.size() > UINT8_MAX || !package_name(s))
            throw std::invalid_argument("invalid native retention package or level name");
        out.push_back(uint8_t(s.size()));
        out.insert(out.end(), s.begin(), s.end());
    };
    uint_le(kVersion, 4);
    const char* revision = AMR_NATIVE_RETENTION_REVISION;
    out.insert(out.end(), revision, revision + kRevisionSize);
    text(manifest.level);
    out.insert(out.end(), manifest.config_digest.begin(), manifest.config_digest.end());
    if (manifest.pack_id.size() != 64 ||
        manifest.pack_id.find_first_not_of("0123456789abcdef") != std::string::npos)
        throw std::invalid_argument("invalid native retention pack-id");
    out.insert(out.end(), manifest.pack_id.begin(), manifest.pack_id.end());
    uint_le(manifest.packages.size(), 4);
    for (const auto& [name, p] : manifest.packages) {
        text(name);
        uint_le(p.size, 8);
        out.insert(out.end(), p.guid.begin(), p.guid.end());
        uint_le(p.exports, 4);
        uint_le(p.rows.size(), 4);
        for (const auto& row : p.rows) {
            uint_le(row.index, 4);
            out.push_back(static_cast<uint8_t>(row.kind));
        }
    }
    Sha256 hash;
    hash.update(out.data(), out.size());
    const auto digest = hash.digest();
    out.insert(out.end(), digest.begin(), digest.end());
    return out;
}
#endif

} // namespace amr
