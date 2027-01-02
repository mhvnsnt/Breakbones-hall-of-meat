#pragma once

// Host only. Read the final UPKs (after stripping), in the same order as
// startup retention. Only the index is sorted by export ordinal.
#include "core/anim.h"
#include "core/body_blob.h"
#include "core/cache_hash.h"
#include "core/native_retention.h"
#include "core/package.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

namespace amr {
enum class AnimationSet { Shared, Edge, Chapter };

inline void cook_animations(const std::filesystem::path& root, AnimationSet set) {
    const bool shared = set == AnimationSet::Shared;
    namespace fs = std::filesystem;
    using Pack = AnimationPack;
    const auto plain = shared ? root / "plain" : root / (set == AnimationSet::Edge ? "sp01_z0" : "E0") / "plain";
    const auto stamp = read_pack_stamp((plain / "me-boot.id").string());
    if (stamp.size() != 64 || std::strlen(body_blob_revision()) != 64)
        throw std::runtime_error("missing animation pack identity in " + plain.string());
    std::map<std::string, fs::path> files;
    const auto collect = [&](const fs::path& dir) {
        if (!fs::is_directory(dir)) return;
        for (const auto& file : fs::directory_iterator(dir)) {
            const auto name = file.path().stem().string();
            if (file.path().extension() == ".upk" && (!shared || Pack::common_index(name) < Pack::shared_count))
                files.emplace(name, file.path());
        }
    };
    collect(plain);
    if (shared) collect(root / "sp01_z0" / "plain");
    package_body_blob_enabled(false);
    Pack::Header h;
    h.shared = shared;
    std::memcpy(h.stamp, stamp.data(), 64);
    std::memcpy(h.revision, body_blob_revision(), 64);
    std::vector<Pack::Row> rows;
    std::vector<uint8_t> payload;
    NativeExportEncoder encoder;
    for (const auto& [name, path] : files) {
        std::string error;
        auto p = Package::load_file(path.string(), Package::Mode::kStream, &error);
        if (!p) throw std::runtime_error(path.string() + ": " + error);
        const auto slot = Pack::common_index(name);
        const auto& exports = p->exports();
        const auto sequence = names().make("AnimSequence"), mesh = names().make("SkeletalMesh");
        std::vector<uint32_t> order;
        for (uint32_t i = 0; i < exports.size(); ++i) {
            const auto& e = exports[i];
            if (e.serial_size <= 0 || (e.object_flags & RF_ClassDefaultObject)) continue;
            const auto cls = p->index_name(e.class_index);
            if (cls == sequence || cls == mesh) order.push_back(i);
        }
        std::sort(order.begin(), order.end(), [&](auto a, auto b) {
            return exports[a].serial_offset < exports[b].serial_offset;
        });
        Sha256 digest;
        for (auto i : order) {
            const auto& e = exports[i];
            const bool is_mesh = p->index_name(e.class_index) == mesh;
            if (slot < Pack::shared_count) {
                std::vector<uint8_t> raw;
                if (!p->read_native_export(i, raw, &error)) throw std::runtime_error(error);
                digest.update(&i, sizeof i);
                digest.update(&e.serial_size, sizeof e.serial_size);
                digest.update(raw.data(), raw.size());
                if (!shared) continue;
            }
            if (is_mesh) {
                if (!p->retain_native_export(i, &error, &encoder)) throw std::runtime_error(error);
            } else {
                CookedBody b;
                const bool tail = read_cooked_body(*p, i, &b) && b.tail < b.size;
                if (!p->retain_native_tail(i, std::move(b.owned), tail ? b.tail : 0, &encoder))
                    throw std::runtime_error("cannot retain sequence in " + name);
            }
            const auto kept = p->share_native_export(i);
            const auto& bytes = *kept.bytes;
            if (rows.size() >= Pack::max_rows || payload.size() + bytes.size() > INT32_MAX - sizeof h - Pack::max_rows * sizeof(Pack::Row))
                throw std::runtime_error("animation pack too large");
            rows.push_back({Pack::key(name), i, uint32_t(e.serial_size), uint32_t(kept.omitted_prefix),
                            uint32_t(kept.native_start), uint32_t(payload.size()), uint32_t(bytes.size()),
                            body_blob_crc32(bytes.data(), bytes.size()), unsigned(is_mesh)});
            payload.insert(payload.end(), bytes.begin(), bytes.end());
            p->drop_native_export(i);
        }
        if (slot < Pack::shared_count) h.common[slot] = digest.digest();
    }
    std::sort(rows.begin(), rows.end());
    h.count = uint32_t(rows.size());
    const uint32_t base = uint32_t(sizeof h + rows.size() * sizeof(Pack::Row));
    for (auto& row : rows) row.offset += base;
    h.crc = Pack::checksum(h, rows);
    const auto path = plain / "animations.anp";
    const auto tmp = plain / "animations.anp.new";
    if (fs::exists(tmp) || fs::is_symlink(tmp)) throw std::runtime_error("unexpected animation staging file");
    std::ofstream out(tmp, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(reinterpret_cast<const char*>(&h), sizeof h);
    if (!rows.empty()) out.write(reinterpret_cast<const char*>(rows.data()), rows.size() * sizeof(Pack::Row));
    if (!payload.empty()) out.write(reinterpret_cast<const char*>(payload.data()), payload.size());
    out.close();
    fs::rename(tmp, path);
    std::cout << (shared ? "shared" : "chapter") << " animations " << rows.size() << " entries "
              << base + payload.size() << " bytes\n";
}
}  // namespace amr
