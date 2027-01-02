// Fast non-cryptographic cache identity: two independently seeded XXH32 lanes.
// Fixed little-endian words, 32-bit arithmetic; not a security signature.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
namespace amr {
class CacheHash {
public:
    CacheHash();
    void update(const void* data, size_t size);
    uint64_t digest() const;
private:
    void block(const uint8_t* p);
    uint32_t state_[2][4];
    uint64_t size_ = 0;
    uint8_t tail_[16]{};
    size_t tail_size_ = 0;
};
using Sha256Digest = std::array<uint8_t,32>;
class Sha256 {
public:
    void update(const void* data, size_t size);
    Sha256Digest digest() const;
private:
    void block(const uint8_t* data);
    uint32_t state_[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                          0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint64_t size_ = 0;
    uint8_t tail_[64]{};
    size_t tail_size_ = 0;
};
bool sha256_file(const std::string& path, uint64_t* size, Sha256Digest* hash);
std::string sha256_hex(const Sha256Digest& hash);
bool cache_hash_file(const std::string& path, uint64_t* size, uint64_t* hash);
}  // namespace amr
