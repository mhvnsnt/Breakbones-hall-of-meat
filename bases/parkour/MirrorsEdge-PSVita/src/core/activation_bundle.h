#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace amr {
// Owner configuration is copied into each loader at creation.
struct IoCounters;
struct BundleConfig { bool enabled=false; std::string directory, pack_id; };
BundleConfig bundle_config();
void bundle_config(BundleConfig config);
struct BundleImage {
    std::unique_ptr<uint8_t[]> data;
    size_t size=0, capacity=0;
    uint64_t bytes=0, reads=0, decode_us=0;
    std::string key;
};
// Workers enqueue diagnostics only; the owner drains them through ScenarioHost.
void bundle_note(std::string line);
std::vector<std::string> bundle_diagnostics();
uint32_t bundle_word(const uint8_t* p);
// Catalog and payload are deployment-bound; source SHA verification is offline.
bool bundle_load(char kind, const std::string& name, uint64_t source_size,
                 BundleImage* image, std::string* error);
bool bundle_load(char kind, const std::string& name, uint64_t source_size,
                 BundleImage* image, std::string* error,
                 const BundleConfig& config, IoCounters& io);
bool bundle_read(const std::string& path, const std::string& key, BundleImage* image,
                 std::string* error);
// Host-only encoder: LZ4 package blocks, zstd-3 collision blocks.
bool bundle_write(const std::string& source, char kind, const std::string& name,
                  const std::vector<uint8_t>& raw, uint32_t reserve,
                  const std::string& directory, std::string* row, std::string* error);
}
