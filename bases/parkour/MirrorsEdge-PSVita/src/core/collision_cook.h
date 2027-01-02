#pragma once
#include <string>
#include <vector>
#include <cstdint>
namespace amr {
class Linker;
struct Object;
// A single, unambiguous level in export order. References use the stable path.
void collision_level_inputs(const std::vector<Object*>& exports, std::vector<uint8_t>* out, size_t first, size_t count);
struct CollisionIdentityCost {
    uint64_t package_stats = 0;
    uint64_t bytes_read = 0;
    uint64_t package_bytes_read = 0;
};
// No cache_file means host cooking: hash complete sources into an unbound draft.
// Runtime: read the small embedded SHA256 identity, stat packages, hash config,
// and match pack-id/core revision. Package bodies are read only with verify.
bool collision_cache_key(Linker& lk, const std::vector<std::string>& levels,
                         const std::string& coalesced, std::vector<uint8_t>* out,
                         std::string* error, const std::string& cache_file = "",
                         const std::string& pack_id_file = "", bool verify = false,
                         CollisionIdentityCost* cost = nullptr);
void collision_cache_inputs(Linker& lk, const std::vector<std::string>& levels,
                            std::vector<uint8_t>* out, bool stable = false,
                            size_t first = 0, size_t count = SIZE_MAX);
}  // namespace amr
