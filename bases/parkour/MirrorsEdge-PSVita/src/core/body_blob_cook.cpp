#include "body_blob_cook.h"

#include <cstdio>
#include <cstring>

#include "body_blob.h"
#include "world_snapshot.h"
#include "cache_hash.h"
#include "collision_revision.h"
#include "lz_block.h"
#include "package.h"

namespace amr {
namespace {

using namespace blobfmt;

void put32(std::vector<uint8_t>& v, uint32_t n) {
    for (int i = 0; i < 4; ++i) v.push_back(uint8_t(n >> (8 * i)));
}
void write32(uint8_t* p, uint32_t n) {
    for (int i = 0; i < 4; ++i) p[i] = uint8_t(n >> (8 * i));
}
void write64(uint8_t* p, uint64_t n) {
    write32(p, uint32_t(n));
    write32(p + 4, uint32_t(n >> 32));
}
void put_bytes(std::vector<uint8_t>& v, const uint8_t* p, size_t n) {
    v.insert(v.end(), p, p + n);
}

// Index value for one export: 0 = no entry, 1 = section 1 with the whole serial
// body (its length is the export's serial size), else 2 + (length - 1) =
// section 2 with that many prefix bytes.
void put_varint(std::vector<uint8_t>& v, uint64_t value) {
    for (;;) {
        const uint8_t byte = uint8_t(value & 0x7F);
        value >>= 7;
        if (value) {
            v.push_back(uint8_t(byte | 0x80));
        } else {
            v.push_back(byte);
            return;
        }
    }
}

// One section: the stored bytes and the block sizes, in 64 KiB raw blocks. A
// block LZ4 cannot make smaller is stored whole; the reader sees
// stored == raw and copies it.
struct Encoded {
    std::vector<uint8_t> stored;
    std::vector<uint32_t> raw_sizes;
    std::vector<uint32_t> stored_sizes;
    std::vector<uint32_t> crcs;
};

bool encode_section(const std::vector<uint8_t>& raw, Encoded* out, std::string* error) {
    out->stored.clear();
    out->raw_sizes.clear();
    out->stored_sizes.clear();
    out->crcs.clear();
    out->stored.reserve(raw.size());
    std::vector<uint8_t> packed;
    for (size_t at = 0; at < raw.size(); at += kBlobBlockBytes) {
        const size_t n = raw.size() - at < kBlobBlockBytes ? raw.size() - at : kBlobBlockBytes;
        if (!lz4_block_encode(raw.data() + at, n, &packed)) {
            if (error) *error = "lz4 encode failed";
            return false;
        }
        const bool smaller = packed.size() < n;
        if (smaller) {
            put_bytes(out->stored, packed.data(), packed.size());
        } else {
            put_bytes(out->stored, raw.data() + at, n);
        }
        out->raw_sizes.push_back(uint32_t(n));
        out->stored_sizes.push_back(uint32_t(smaller ? packed.size() : n));
        out->crcs.push_back(body_blob_crc32(smaller ? packed.data() : raw.data() + at,
                                           smaller ? packed.size() : n));
    }
    return true;
}

// Size and CRC-32 of a whole file: the source identity the stage tool checks.
bool crc32_file(const std::string& path, uint64_t* size, uint32_t* crc) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> chunk(1 << 16);
    uint64_t total = 0;
    uint32_t value = 0;
    for (;;) {
        const size_t got = std::fread(chunk.data(), 1, chunk.size(), f);
        if (got) {
            value = body_blob_crc32(chunk.data(), got, value);
            total += got;
        }
        if (got < chunk.size()) break;
    }
    const bool bad = std::ferror(f) != 0;
    std::fclose(f);
    if (bad) return false;
    if (size) *size = total;
    if (crc) *crc = value;
    return true;
}

std::string stem_of(const std::string& path) {
    std::string stem = path;
    const size_t slash = stem.find_last_of("/\\:");
    if (slash != std::string::npos) stem = stem.substr(slash + 1);
    const size_t dot = stem.find('.');
    if (dot != std::string::npos) stem = stem.substr(0, dot);
    return stem;
}

}  // namespace

bool body_cook_package(const std::string& upk_path, const std::string& pack_id,
                       const std::string& revision, const std::string& out_path, bool write,
                       BodyCookInfo* info, std::string* error) {
    BodyCookInfo local;
    BodyCookInfo* out = info ? info : &local;
    *out = BodyCookInfo{};
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    const std::string rev = revision.empty() ? std::string(AMR_COLLISION_REVISION) : revision;
    if (rev.size() != 64 || rev.find_first_not_of("0123456789abcdef") != std::string::npos)
        return fail("core revision must be 64 lowercase hex characters");
    const std::string id = pack_id.empty() ? std::string(64, '0') : pack_id;
    if (id.size() != 64 || id.find_first_not_of("0123456789abcdef") != std::string::npos)
        return fail("pack id must be 64 lowercase hex characters or empty");

    // The cook asks the package reader for the bytes it serves, so it must not
    // itself use a blob that happens to sit beside the source package.
    const bool blob_was = package_body_blob_enabled();
    package_body_blob_enabled(false);
    std::string err;
    std::unique_ptr<Package> pkg = Package::load_file(upk_path, Package::Mode::kStream, &err);
    package_body_blob_enabled(blob_was);
    if (!pkg) return fail("open " + upk_path + ": " + err);

    out->name = stem_of(upk_path);
    out->source_bytes = pkg->file_size();

    // Section 0 is the loader's own table window, so parse_maps gets the same
    // bytes from the blob as it gets from the file.
    uint64_t base = 0, end = 0;
    Package::table_region(pkg->file_size(), pkg->summary(), &base, &end);
    if (end <= base || end - base > (16u << 20)) return fail("unexpected table region");
    std::vector<uint8_t> raw[kBlobSections];
    raw[0].resize(size_t(end - base));
    if (!pkg->read_range(base, raw[0].data(), raw[0].size())) return fail("table read");

    std::vector<uint8_t> index;
    std::vector<uint8_t> body;
    for (size_t e = 0; e < pkg->exports().size(); ++e) {
        bool whole = true;
        if (!pkg->cooked_body(e, &body, &whole))
            return fail("body of export " + std::to_string(e));
        ++out->exports;
        if (body.empty()) {
            // No body at all: nothing to serve and nothing to index.
            put_varint(index, 0);
            ++out->none;
            continue;
        }
        if (whole) {
            put_varint(index, 1);
            ++out->wholes;
        } else {
            put_varint(index, 2 + uint64_t(body.size() - 1));
            ++out->prefixes;
        }
        put_bytes(raw[whole ? 1 : 2], body.data(), body.size());
    }
    const bool snapshot = pkg->summary().is_me();
    if (snapshot && !wsn::cook(std::move(pkg), base, raw[0])) return fail("WSN1 export layout");
    put_bytes(raw[0], index.data(), index.size());

    Encoded enc[kBlobSections];
    for (int s = 0; s < kBlobSections; ++s) {
        if (!encode_section(raw[s], &enc[s], error)) return false;
        out->raw[s] = raw[s].size();
        out->stored[s] = enc[s].stored.size();
        out->blocks[s] = uint32_t(enc[s].stored_sizes.size());
        raw[s].clear();
        raw[s].shrink_to_fit();
    }
    uint32_t block_count = 0;
    uint64_t stored_total = 0;
    for (int s = 0; s < kBlobSections; ++s) {
        block_count += uint32_t(enc[s].stored_sizes.size());
        stored_total += enc[s].stored.size();
    }
    const uint32_t header_bytes = uint32_t(kHeaderBase + size_t(block_count) * kBlockDesc);
    const uint64_t file_bytes = uint64_t(header_bytes) + stored_total;
    if (file_bytes > 0x7FFFFFFFull) return fail("file exceeds the 32-bit budget");

    // Source identity: a CRC-32 of the exact .upk bytes this blob was cooked
    // from, so the stage tool can refuse a stale draft with one C-speed pass
    // over the package (the same primitive as the per-block check).
    uint64_t source_bytes = 0;
    uint32_t source_crc = 0;
    if (!crc32_file(upk_path, &source_bytes, &source_crc)) return fail("hash source");
    if (source_bytes != out->source_bytes) return fail("source size changed");

    std::vector<uint8_t> file;
    file.assign(kHeaderBase, 0);
    std::memcpy(file.data() + kOffMagic, "AMB1", 4);
    write32(file.data() + kOffVersion, snapshot ? kSnapshotBlobVersion : kBlobVersion);
    std::memcpy(file.data() + kOffRevision, rev.data(), 64);
    std::memcpy(file.data() + kOffPackId, id.data(), 64);
    write32(file.data() + kOffExportCount, uint32_t(out->exports));
    write32(file.data() + kOffIndexBytes, uint32_t(index.size()));
    write32(file.data() + kOffSectionCount, uint32_t(kBlobSections));
    write32(file.data() + kOffBlockCount, block_count);
    write32(file.data() + kOffHeaderBytes, header_bytes);
    write32(file.data() + kOffFileBytes, uint32_t(file_bytes));
    write64(file.data() + kOffSourceSize, source_bytes);
    write32(file.data() + kOffSourceCrc, source_crc);
    // Sections in file order: contiguous blocks, stored bytes back to back.
    uint32_t first = 0;
    uint32_t off = header_bytes;
    for (int s = 0; s < kBlobSections; ++s) {
        uint8_t* desc = file.data() + kOffSections + size_t(s) * kSectionDesc;
        write32(desc, out->raw[s] ? uint32_t(out->raw[s]) : 0);
        write32(desc + 4, out->blocks[s]);
        write32(desc + 8, uint32_t(enc[s].stored.size()));
        write32(desc + 12, first);
        write32(desc + 16, off);
        first += out->blocks[s];
        off += uint32_t(enc[s].stored.size());
    }
    std::vector<uint8_t> table;
    table.reserve(size_t(block_count) * kBlockDesc);
    for (int s = 0; s < kBlobSections; ++s)
        for (size_t b = 0; b < enc[s].stored_sizes.size(); ++b) {
            put32(table, enc[s].raw_sizes[b]);
            put32(table, enc[s].stored_sizes[b]);
            put32(table, enc[s].crcs[b]);
        }
    put_bytes(file, table.data(), table.size());
    // The header CRC covers the identity fields and the block table; it is
    // written last, over the header with its own field zeroed.
    write32(file.data() + kOffHeaderCrc,
            body_blob_crc32(file.data(), size_t(header_bytes)));
    for (int s = 0; s < kBlobSections; ++s) put_bytes(file, enc[s].stored.data(), enc[s].stored.size());

    Sha256 whole;
    whole.update(file.data(), file.size());
    out->sha256 = sha256_hex(whole.digest());
    out->file_bytes = file.size();
    if (write) {
        std::FILE* f = std::fopen(out_path.c_str(), "wb");
        if (!f) return fail("cannot create " + out_path);
        const bool ok = std::fwrite(file.data(), 1, file.size(), f) == file.size();
        const bool closed = std::fclose(f) == 0;
        if (!ok || !closed) return fail("write failed: " + out_path);
    }
    if (error) error->clear();
    return true;
}

}  // namespace amr
