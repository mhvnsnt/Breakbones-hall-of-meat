#include "world_snapshot.h"
#include "body_blob.h"
#include "linker.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace amr::wsn {
namespace {
uint32_t package_crc(const Package& p) {
    const auto name = NameTable::lower(p.name());
    return body_blob_crc32(name.data(), name.size());
}

void put(uint8_t* p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i));
}
}  // namespace

bool cook(std::unique_ptr<Package> p, uint64_t base, std::vector<uint8_t>& tables) {
    const auto& s = p->summary();
    if (!s.is_me() || s.export_offset < s.name_offset ||
        int64_t(s.export_offset) < int64_t(s.import_offset) + int64_t(s.import_count) * 28 ||
        uint64_t(s.export_offset) - base > tables.size()) return false;
    const auto prefix = size_t(s.export_offset - base);
    const auto n = p->exports().size();
    std::vector<uint8_t> out(sizeof(Header) + n * (sizeof(PathKey) + sizeof(Export)) + prefix);
    auto* h = out.data();
    put(h, magic);
    put(h + 4, version);
    put(h + 8, uint32_t(n));
    put(h + 12, uint32_t(prefix));
    put(h + 16, package_crc(*p));
    std::memcpy(h + 20, s.guid.data(), s.guid.size());
    auto* keys = h + sizeof(Header);
    auto* columns = keys + n * sizeof(PathKey);
    std::copy_n(tables.data(), prefix, columns + n * sizeof(Export));

    // A package can have several entries for one interned name. All map to
    // the same Name on read. Always take the first, irrespective of hash order.
    std::unordered_map<uint32_t, uint32_t> local;
    for (size_t i = 0; i < p->name_map().size(); ++i)
        local.emplace(p->name_map()[i].index, uint32_t(i));
    uint32_t end = 0;
    for (size_t i = 0; i < n; ++i) {
        const auto& e = p->exports()[i];
        const Export row{{uint32_t(e.class_index), uint32_t(e.super_index), uint32_t(e.outer),
            local.at(e.name.index), uint32_t(e.name.number), uint32_t(e.archetype),
            uint32_t(e.object_flags), uint32_t(e.object_flags >> 32), uint32_t(e.serial_size),
            uint32_t(e.serial_offset) - end, e.export_flags}};
        for (size_t j = 0; j < Count; ++j) put(columns + 4 * (j * n + i), row.words[j]);
        end = uint32_t(e.serial_offset) + uint32_t(e.serial_size);
    }
    const auto hashes = Linker::cook_path_hashes(std::move(p));
    for (size_t i = 0; i < n; ++i) put(keys + i * sizeof(PathKey), hashes[i]);
    tables.swap(out);
    return true;
}

bool valid(const Package& p, const uint8_t* data, size_t bytes) {
    const auto& s = p.summary();
    if (!s.is_me() || bytes < sizeof(Header) || word(data) != magic || word(data + 4) != version ||
        word(data + 8) != uint32_t(s.export_count) || word(data + 16) != package_crc(p) ||
        std::memcmp(data + 20, s.guid.data(), s.guid.size()) != 0) return false;
    const int64_t prefix = int64_t(s.export_offset) - std::min(s.name_offset, s.import_offset);
    return prefix >= 0 && word(data + 12) == uint64_t(prefix) &&
        sizeof(Header) + uint64_t(word(data + 8)) * (sizeof(PathKey) + sizeof(Export)) + prefix == bytes;
}

bool restore(const uint8_t* columns, const std::vector<Name>& names,
             std::vector<ExportEntry>& exports, int32_t limit) {
    const size_t n = exports.size();
    uint32_t end = 0;
    for (size_t i = 0; i < n; ++i) {
        const auto get = [&](Column col) { return word(columns + 4 * (size_t(col) * n + i)); };
        const auto name = get(NameIndex);
        const uint32_t at = end + get(OffsetDelta);
        if (name >= names.size() || at > uint32_t(limit) || get(Size) > uint32_t(limit) - at) return false;
        auto& e = exports[i];
        e.class_index = int32_t(get(Class));
        e.super_index = int32_t(get(Super));
        e.outer = int32_t(get(Outer));
        e.name = {names[name].index, int32_t(get(Number))};
        e.archetype = int32_t(get(Archetype));
        e.object_flags = get(FlagsLow) | uint64_t(get(FlagsHigh)) << 32;
        e.serial_offset = int32_t(at);
        e.serial_size = int32_t(get(Size));
        e.export_flags = get(ExportFlags);
        end = at + get(Size);
    }
    return true;
}
}  // namespace amr::wsn
