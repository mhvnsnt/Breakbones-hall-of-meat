// WSN1, the export map and initial PathIndex keys in AMB1 section zero.
// Serialized as little-endian words, never as native C++ objects.
#pragma once
#include "package.h"

namespace amr::wsn {
constexpr uint32_t magic = 0x314e5357;  // WSN1
constexpr uint32_t version = 1;
struct Header {
    uint32_t magic, version, exports, prefix, package_crc;
    uint8_t guid[16];
};
static_assert(sizeof(Header) == 36 && alignof(Header) == 4);
struct PathKey { uint32_t hash; };
static_assert(sizeof(PathKey) == 4 && alignof(PathKey) == 4);

// One column at a time for LZ4. Names are package-local, including the
// instance number. The offset is relative to the preceding body's end.
enum Column : size_t {
    Class, Super, Outer, NameIndex, Number, Archetype, FlagsLow, FlagsHigh,
    Size, OffsetDelta, ExportFlags, Count
};
struct Export { uint32_t words[Count]; };
static_assert(sizeof(Export) == 44 && alignof(Export) == 4);

inline uint32_t word(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

// Takes the same unlinked package used for the body cook.
bool cook(std::unique_ptr<Package> package, uint64_t base, std::vector<uint8_t>& tables);
bool valid(const Package& package, const uint8_t* data, size_t bytes);
bool restore(const uint8_t* columns, const std::vector<Name>& names,
             std::vector<ExportEntry>& exports, int32_t limit);
}  // namespace amr::wsn
