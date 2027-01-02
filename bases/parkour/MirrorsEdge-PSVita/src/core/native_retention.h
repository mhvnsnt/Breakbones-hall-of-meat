#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace amr {

class Linker;
class Package;

std::string read_pack_stamp(const std::string& path);

enum class RetainedKind : uint8_t { Sequence = 1, SkeletalMesh, BreakableMesh, Terrain };
struct RetentionRow {
    uint32_t index; // Zero-based package export ordinal, not a linker object ID.
    RetainedKind kind;
};
struct RetentionPackage {
    uint64_t size = 0;
    std::array<uint8_t, 16> guid{};
    uint32_t exports = 0;
    std::vector<RetentionRow> rows;
};

class NativeRetention {
public:
    std::string level;
    std::string pack_id;
    std::array<uint8_t, 32> config_digest{};
    std::map<std::string, RetentionPackage> packages;

    // Missing is the only case in which the caller uses the legacy walk.
    enum class Open { Missing, Ready, Invalid };
    Open open(const std::string& path, const std::string& expected_level, std::string& error);
    bool validate(const Package& package, std::string& error) const;
    void stage(Linker& linker, const Package& package) const;
};

#ifndef __vita__
std::vector<uint8_t> encode_native_retention(const NativeRetention& manifest);
#endif

} // namespace amr
