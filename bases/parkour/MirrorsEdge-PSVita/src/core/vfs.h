#pragma once
#include "file_version.h"
#include <cstdio>
#include <memory>
#include <sstream>
#include <vector>
#include <unordered_set>

namespace amr::vfs {
// MPK1 is little endian on disk. All offsets are absolute except path_off.
constexpr uint32_t block_size = 65536;
struct MpkHeader {
    char magic[4] = {'M','P','K','1'};
    uint32_t version = 1, flags = 1, block = block_size;
    uint32_t entries = 0, payloads = 0, blocks = 0, strings = 0;
    uint64_t index_offset = 64, payload_offset = 0, file_size = 0;
    uint32_t crc = 0, reserved = 0;
};
struct MpkEntry {
    uint64_t hash;
    uint32_t path_off;
    uint16_t length, reserved;
    uint32_t payload, dir_hash;
};
struct MpkPayload {
    uint64_t offset, raw, stored;
    uint32_t first;
    uint16_t count;
    uint8_t codec, flags;
};
struct MpkBlock { uint32_t stored, crc; };
static_assert(sizeof(MpkHeader)==64 && sizeof(MpkEntry)==24 &&
              sizeof(MpkPayload)==32 && sizeof(MpkBlock)==8);
struct Index {
    MpkHeader header;
    std::vector<MpkEntry> entries;
    std::vector<MpkPayload> payloads;
    std::vector<MpkBlock> blocks;
    std::string paths;
    uint32_t checksum() const;
    uint64_t data_start() const;
};
std::string normalize(std::string path);
uint64_t path_hash(const std::string& path);
bool mount_pack(const std::string& path, const std::string& root, std::string* error = nullptr);
void unmount_pack(const std::string& path);
bool packed_version(const std::string& path, FileVersion& version);
bool exists(const std::string& path);
bool stat_size(const std::string& path, uint64_t* size);
bool list_dir(const std::string& dir, std::vector<std::string>* names);

// Boot switches are a snapshot of loose files only. A failed scan falls back to stat.
class BootFlags {
    std::string root_;
    std::unordered_set<std::string> flags_;
    bool complete_ = false;
public:
    void scan(const std::string& root);
    bool has(const std::string& name) const;
};

// Changes only when a pack containing settings is replaced, mounted or detached.
uint32_t config_generation();
#ifdef AMR_TEST_SWITCHES
unsigned loose_probes();
bool has_decode_pool();
#endif
struct Archive;
class File {
public:
    static std::unique_ptr<File> open(const std::string& path, std::string* error = nullptr);
    uint64_t size() const { return payload_.raw; }
    uint64_t tell() const { return cursor_; }
    bool seek(uint64_t offset);
    size_t read(void* dst, size_t n);
    bool read_at(uint64_t offset, void* dst, size_t n) const;
    bool backing_slice(std::string* path, uint64_t* base) const;
    bool version(FileVersion& version) const;
private:
    File() = default;
    friend FILE* open_stdio(const std::string&);
    static std::unique_ptr<File> open_packed(const std::string& path);
    std::shared_ptr<Archive> archive_;
    MpkPayload payload_{};
    uint64_t cursor_ = 0;
};

// Adapters for existing parsers. Text is bounded, bulk assets stay seekable.
FILE* open_stdio(const std::string& path);
std::istringstream input(const std::string& path, std::ios::openmode = std::ios::in);
} // namespace amr::vfs
