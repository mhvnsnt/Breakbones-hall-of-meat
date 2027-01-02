#include "vita/sp00_celeste_fallback.h"
#include "core/vfs.h"
#include <chrono>
#include <cstdio>

namespace amr::vita {
namespace {
constexpr char clip[] = "celeste-stand.van";

bool write_pack(FILE* out, vfs::File& source) {
    vfs::Index index;
    auto& h = index.header;
    h.entries = h.payloads = 1;
    h.strings = sizeof clip;
    index.paths.assign(clip, sizeof clip);
    h.payload_offset = index.data_start();
    h.file_size = h.payload_offset + source.size();
    index.entries.push_back({vfs::path_hash(clip), 0, sizeof clip - 1, 0, 0,
                             uint32_t(vfs::path_hash(""))});
    index.payloads.push_back({h.payload_offset, source.size(), source.size(), 0, 0, 0, 0});
    // Raw MPK1 payloads have no blocks. The CRC covers the header and index.
    h.crc = index.checksum();
    auto put = [out](const auto& record) {
        return std::fwrite(&record, sizeof record, 1, out) == 1;
    };
    unsigned char buffer[8192]{};
    const auto padding = h.payload_offset - sizeof h - sizeof(vfs::MpkEntry) -
                         sizeof(vfs::MpkPayload) - sizeof clip;
    if (!put(h) || !put(index.entries.front()) || !put(index.payloads.front()) ||
        !put(clip) || padding > sizeof buffer || std::fwrite(buffer, 1, padding, out) != padding) return false;

    while (source.tell() < source.size()) {
        const auto n = source.read(buffer, sizeof buffer);
        if (!n || std::fwrite(buffer, 1, n, out) != n) return false;
    }
    return true;
}
}

Sp00CelesteFallback::Sp00CelesteFallback(const std::string& dir) : Sp00CelesteFallback() {
    if (vfs::exists(dir + "/" + clip)) return;

    // The training character directory is two levels below the installation root.
    const auto parent = dir.find_last_of("/\\");
    if (parent == dir.npos || !parent) return;
    const auto split = dir.find_last_of("/\\", parent - 1);
    const auto root = dir.substr(0, split + 1);
    auto source = vfs::File::open(root + "sp01_z0/scene/characters/" + clip);
    if (!source) source = vfs::File::open(root + "sp01b/characters/" + clip);
    if (!source || !source->size() || source->size() > INT32_MAX - 4096) return;

    // Use the existing writable root even on first boot, before a save exists.
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto path = root + ".sp00-celeste-" + std::to_string(stamp) + ".mpk";
    std::unique_ptr<FILE, decltype(&std::fclose)> out(std::fopen(path.c_str(), "wbx"), std::fclose);
    if (!out) return;
    path_.swap(path);
    if (!write_pack(out.get(), *source) || std::fclose(out.release())) return;
    mounted_ = vfs::mount_pack(path_, dir);
}

Sp00CelesteFallback::~Sp00CelesteFallback() {
    if (mounted_) vfs::unmount_pack(path_);
    if (!path_.empty()) std::remove(path_.c_str());
}
}
