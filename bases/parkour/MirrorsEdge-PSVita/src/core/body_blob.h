// AMB1: the cooked per-package body blob.
//
// Startup serves about 22.7 MB of package bytes to the parsers on the console:
// the name/import/export tables, every field body and the first ~394 bytes of
// every instance body (the loader's tagged-list scan). Those bytes never change
// for a given package, so they are cooked once into <pack>.amb beside the .upk
// and stored as three LZ4-block sections, each fetched with one sequential
// read:
//
//   section 0  the table run (WSN1 for v536 in AMB1 v3), followed by the per-export index
//   section 1  every field export's whole serial body (and any instance body
//              whose tagged list did not walk, which the loader reads whole)
//   section 2  every instance export's first instance_prefix_length() bytes
//
// The reader serves the same bytes `export_reader()` serves today, so no
// parser changes. Identity is the core revision plus the pack id the deployed
// pack was stamped with (the same pair world.acc carries); any mismatch, a
// corrupt header, a failed block checksum or a short read drops the blob and
// the package takes the file path it took before.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "package.h"

namespace amr {

class PackageFile;

constexpr uint32_t kBlobMagic = 0x31424d41u;  // "AMB1" little-endian
constexpr uint32_t kBlobVersion = 2;
constexpr uint32_t kSnapshotBlobVersion = 3;
constexpr int kBlobSections = 3;
constexpr uint32_t kBlobBlockBytes = 64 * 1024;

// Header layout, little-endian. The cook writes it and the reader checks it, so
// the offsets live in one place. Integrity is two CRCs, not a hash pass: one
// over the header (which carries the identity), one per stored block, verified
// as the block is decoded:
//
//   +0    "AMB1", u32 version, 64 core revision (hex), 64 pack id (hex)
//   +136  u32 export_count, u32 index bytes, u32 section count, u32 block count
//   +152  u32 header bytes, u32 file bytes, u64 source bytes, u32 source CRC
//   +172  u32 header CRC (over this header with the CRC field zeroed)
//   +176  3 x { u32 raw_len, u32 nblocks, u32 ncomp, u32 first_block, u32 off }
//         block table: { u32 raw, u32 stored, u32 CRC }, one per 64 KiB block
//         the stored block bytes, sections and blocks in file order
namespace blobfmt {
constexpr size_t kOffMagic = 0;
constexpr size_t kOffVersion = 4;
constexpr size_t kOffRevision = 8;      // 64 ASCII hex, not terminated
constexpr size_t kOffPackId = 72;       // 64 ASCII hex, not terminated
constexpr size_t kOffExportCount = 136;
constexpr size_t kOffIndexBytes = 140;
constexpr size_t kOffSectionCount = 144;
constexpr size_t kOffBlockCount = 148;
constexpr size_t kOffHeaderBytes = 152;
constexpr size_t kOffFileBytes = 156;
constexpr size_t kOffSourceSize = 160;
constexpr size_t kOffSourceCrc = 168;
constexpr size_t kOffHeaderCrc = 172;
constexpr size_t kOffSections = 176;
constexpr size_t kSectionDesc = 20;     // raw_len, nblocks, ncomp, first_block, payload_off
constexpr size_t kBlockDesc = 12;       // raw, stored (equal means stored raw), CRC
constexpr size_t kHeaderBase = kOffSections + size_t(kBlobSections) * kSectionDesc;
}  // namespace blobfmt

// One startup phase's body-blob work, for the phase line: the sections it
// decoded and the export bodies it served.
struct BodyBlobCounters {
    uint64_t packages = 0;   // packages opened in kStream mode
    uint64_t used = 0;       // blobs that passed the identity check
    uint64_t sections[kBlobSections] = {};
    uint64_t reads[kBlobSections] = {};
    uint64_t stored[kBlobSections] = {};   // bytes read from the card
    uint64_t raw[kBlobSections] = {};      // bytes decoded
    uint64_t read_us[kBlobSections] = {};
    uint64_t decode_us[kBlobSections] = {};
    uint64_t bodies = 0;     // export bodies served from a blob
    uint64_t body_bytes = 0;
    // "Core(pack id) Engine(absent)": why a package (or one of its sections)
    // kept the file path. Bounded so one broken pack cannot flood the log.
    std::string misses;
    uint64_t miss_bytes = 0;  // length of `misses`, so a phase reports only its own
};
BodyBlobCounters body_blob_counters();
BodyBlobCounters body_blob_delta(const BodyBlobCounters& before);
const char* body_blob_section_name(int index);  // "tables", "fields", "prefixes"
// The compiled core revision the blob identity is checked against (64 hex).
const char* body_blob_revision();
// CRC-32 (the zlib polynomial, same bytes as Python's zlib.crc32): the cook's
// source identity and the per-block payload check. A table loop at C speed on
// both targets, where a SHA256 pass costs the A9 ~0.15 s per startup.
uint32_t body_blob_crc32(const void* data, size_t n, uint32_t seed = 0);
// One line: which path the load took (blob or package file) and why.
std::string body_blob_path_line();

// The pack id the deployed pack carries (data/amr/pack-id). Empty disables the
// blob path: without a stamp there is nothing to check the cooked bytes
// against. Set by the scenario before the packages load.
void package_body_pack_id(const std::string& id);
const std::string& package_body_pack_id();
// AMR_BODY_BLOB=0 (host) / an explicit call turns the path off for A/B runs.
void package_body_blob_enabled(bool on);
bool package_body_blob_enabled();
bool package_body_blob_enabled(PackageLoadContext& context);

// The .amb path that belongs to a .upk: same directory and stem, .amb suffix.
std::string body_blob_path(const std::string& package_path);

class BodyBlob {
public:
    // Reads and validates the header, the block table and section 0 (the tables
    // plus the index), against `pack_id` and the compiled core revision.
    // Returns nullptr and fills *why on any failure; nothing is served then.
    static std::unique_ptr<BodyBlob> open(const Package& package, const std::string& path,
                                          std::string* why,
                                          PackageLoadContext& context);
    void use_context(PackageLoadContext& context);
    ~BodyBlob();
    BodyBlob(const BodyBlob&) = delete;
    BodyBlob& operator=(const BodyBlob&) = delete;

    // Decodes the per-export index against the package's export table: every
    // entry must name a section and fit it, and the entries must add up to the
    // section lengths exactly. False means the package takes the file path.
    bool bind(const std::vector<ExportEntry>& exports, std::string* why);

    // Section 0's table run (without the index), for parse_maps.
    const uint8_t* tables(size_t* bytes) const;
    // The bytes the cook has for export e: false when it has no entry.
    bool body(size_t e, const uint8_t** data, uint32_t* bytes) const;
    // Which section served export e (1 = whole body, 2 = instance prefix).
    int section_of(size_t e) const;

    // Frees section 0 once parse_maps and bind() have consumed it: the maps and
    // the per-export entries are copies, so the table bytes are not needed again
    // and they are the largest resident piece.
    void release_tables();
    bool snapshot() const { return version_ == kSnapshotBlobVersion; }
    // Move the keys out at registration. No second index outlives the boot.
    std::vector<uint8_t> take_path_keys();
    // Drops the decoded sections. The header and index stay, so a later call
    // reports "no body" and the loader reads the package file instead.
    void release();
    uint64_t resident() const;
    uint64_t stored_bytes() const;
    uint64_t raw_bytes() const;

private:
    struct Section {
        uint32_t raw_len = 0;
        uint32_t nblocks = 0;
        uint32_t ncomp = 0;
        uint32_t first_block = 0;
        uint32_t payload_off = 0;
        std::vector<uint8_t> data;  // decoded, empty until first use
        bool decoded = false;
        bool failed = false;
        uint8_t open_failures = 0;
    };
    struct Block {
        uint32_t raw = 0;
        uint32_t stored = 0;  // equal to raw when the block is stored whole
        uint32_t crc = 0;     // CRC-32 of the stored bytes
    };
    struct Entry {
        uint32_t section = 0;  // 0 = no entry, 1 = whole body, 2 = prefix
        uint32_t offset = 0;
        uint32_t length = 0;
    };

    explicit BodyBlob(PackageLoadContext& context) : context_(&context) {}
    PackageLoadContext* context_;
    bool decode_section(int index);

    std::string name_;
    std::string path_;
    uint64_t package_bytes_ = 0;
    uint64_t file_bytes_ = 0;
    uint32_t export_count_ = 0;
    uint32_t index_bytes_ = 0;
    uint32_t version_ = 0;
    uint32_t header_bytes_ = 0;
    uint64_t source_size_ = 0;
    uint32_t source_crc_ = 0;
    Section sections_[kBlobSections];
    std::vector<Block> blocks_;
    std::vector<Entry> entries_;
    std::unique_ptr<PackageFile> file_;
};

}  // namespace amr
