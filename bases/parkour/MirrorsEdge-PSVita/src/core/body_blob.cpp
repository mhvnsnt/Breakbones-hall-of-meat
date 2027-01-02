#include "arrival_timing.h"
#include "package_load_context.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "collision_revision.h"
#include "world_snapshot.h"
#include "lz_block.h"
#include "perf.h"

namespace amr {
namespace {

using namespace blobfmt;
constexpr uint32_t kMaxSectionRaw = 64u * 1024u * 1024u;
constexpr uint32_t kMaxBlocks = 1u << 20;

uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
uint64_t get64(const uint8_t* p) { return uint64_t(get32(p)) | (uint64_t(get32(p + 4)) << 32); }
bool hex_ish(const char* text, size_t n) {
    if (n == 0) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}


// AMR_BODY_BLOB=0 turns the blob path off for an A/B run from one build.
void init_blob_env(PackageLoadContext& context) {
    if (context.blob_env_read) return;
    context.blob_env_read = true;
    const char* v = std::getenv("AMR_BODY_BLOB");
    if (!v || !*v) return;
    if (*v == '0' || *v == 'n' || *v == 'N' || *v == 'o' || *v == 'O') context.blob_enabled = false;
}

void note_miss(BodyBlobCounters& counters, const std::string& name, const std::string& why) {
    if (counters.misses.size() > 8192) return;
    if (!counters.misses.empty()) counters.misses += ' ';
    counters.misses += name + "(" + why + ")";
    counters.miss_bytes = counters.misses.size();
}

// Slicing-by-8 tables: the same CRC-32 as zlib, about three times the byte-at-
// a-time loop on the A9 and no pass over the payload beyond the one the decode
// already makes.

struct CrcTable {
    uint32_t rows[8][256] = {};
    constexpr CrcTable() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            rows[0][i] = c;
        }
        for (int t = 1; t < 8; ++t)
            for (uint32_t i = 0; i < 256; ++i) {
                const uint32_t prev = rows[t - 1][i];
                rows[t][i] = rows[0][prev & 0xFF] ^ (prev >> 8);
            }
    }
};
constexpr CrcTable kCrcTable;

// Varint (LEB128) over the index stream.
bool read_varint(const std::vector<uint8_t>& raw, size_t* at, uint64_t* out) {
    uint64_t value = 0;
    int shift = 0;
    for (;;) {
        if (*at >= raw.size() || shift > 28) return false;
        const uint8_t byte = raw[(*at)++];
        value |= uint64_t(byte & 0x7F) << shift;
        if (!(byte & 0x80)) break;
        shift += 7;
    }
    *out = value;
    return true;
}

}  // namespace

uint32_t body_blob_crc32(const void* data, size_t n, uint32_t seed) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint32_t crc = ~seed;
    while (n >= 8) {
        const uint32_t one = crc ^ (uint32_t(p[0]) | uint32_t(p[1]) << 8 |
                                    uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24);
        const uint32_t two = uint32_t(p[4]) | uint32_t(p[5]) << 8 | uint32_t(p[6]) << 16 |
                             uint32_t(p[7]) << 24;
        crc = kCrcTable.rows[7][one & 0xFF] ^ kCrcTable.rows[6][(one >> 8) & 0xFF] ^
              kCrcTable.rows[5][(one >> 16) & 0xFF] ^ kCrcTable.rows[4][one >> 24] ^
              kCrcTable.rows[3][two & 0xFF] ^ kCrcTable.rows[2][(two >> 8) & 0xFF] ^
              kCrcTable.rows[1][(two >> 16) & 0xFF] ^ kCrcTable.rows[0][two >> 24];
        p += 8;
        n -= 8;
    }
    while (n--) crc = kCrcTable.rows[0][(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

BodyBlobCounters body_blob_counters() { return owner_package_context().blobs; }

BodyBlobCounters body_blob_delta(const BodyBlobCounters& before) {
    const auto& counters = owner_package_context().blobs;
    BodyBlobCounters d = counters;
    d.packages -= before.packages;
    d.used -= before.used;
    d.bodies -= before.bodies;
    d.body_bytes -= before.body_bytes;
    // Only the misses recorded since `before`: a phase reports what went wrong
    // in it, not the load phase's list again.
    if (before.miss_bytes < counters.misses.size())
        d.misses = counters.misses.substr(size_t(before.miss_bytes));
    else
        d.misses.clear();
    d.miss_bytes = counters.misses.size();
    for (int i = 0; i < kBlobSections; ++i) {
        d.sections[i] -= before.sections[i];
        d.reads[i] -= before.reads[i];
        d.stored[i] -= before.stored[i];
        d.raw[i] -= before.raw[i];
        d.read_us[i] = d.read_us[i] > before.read_us[i] ? d.read_us[i] - before.read_us[i] : 0;
        d.decode_us[i] =
            d.decode_us[i] > before.decode_us[i] ? d.decode_us[i] - before.decode_us[i] : 0;
    }
    return d;
}

const char* body_blob_section_name(int index) {
    switch (index) {
        case 0: return "tables";
        case 1: return "fields";
        case 2: return "prefixes";
        default: return "?";
    }
}

const char* body_blob_revision() { return AMR_COLLISION_REVISION; }

std::string body_blob_path_line() {
    const auto& context = owner_package_context();
    const auto& counters = context.blobs;
    if (!context.blob_enabled)
        return "body blob: off (AMR_BODY_BLOB=0), every body comes from the package file";
    if (context.pack_id.size() != 64)
        return "body blob: no pack-id stamp, every body comes from the package file";
    std::string out = "body blob: " + std::to_string(counters.used) + "/" +
                      std::to_string(counters.packages) + " packages use AMB1 (pack id " +
                      context.pack_id.substr(0, 8) + ", core revision " +
                      std::string(AMR_COLLISION_REVISION).substr(0, 8) + ")";
    if (counters.misses.empty()) {
        out += ", no fallbacks";
    } else {
        out += ", package file for " + counters.misses;
    }
    return out;
}

void package_body_pack_id(const std::string& id) { owner_package_context().pack_id = id; }
const std::string& package_body_pack_id() { return owner_package_context().pack_id; }
void package_body_blob_enabled(bool on) {
    auto& context = owner_package_context();
    context.blob_env_read = true;
    context.blob_enabled = on;
}
bool package_body_blob_enabled() {
    return package_body_blob_enabled(owner_package_context());
}
bool package_body_blob_enabled(PackageLoadContext& context) {
    init_blob_env(context);
    return context.blob_enabled;
}

std::string body_blob_path(const std::string& package_path) {
    std::string out = package_path;
    const size_t dot = out.find_last_of('.');
    const size_t slash = out.find_last_of("/\\:");
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
        out.resize(dot);
    out += ".amb";
    return out;
}

std::unique_ptr<BodyBlob> BodyBlob::open(const Package& package, const std::string& path,
                                         std::string* why,
                                         PackageLoadContext& context) {
    const auto& name = package.name();
    const auto package_bytes = package.file_size();
    auto& counters = context.blobs;
    auto fail = [&](const std::string& text) {
        note_miss(counters, name, text);
        if (why) *why = text;
        return nullptr;
    };
    ++counters.packages;
    if (!package_body_blob_enabled(context)) return fail("off");
    if (context.pack_id.size() != 64) return fail("pack-id absent");
    std::string error;
    auto file = PackageFile::open(path, &error, context);
    if (!file) return fail(error);
    const uint64_t size = file->size();
    if (size < kHeaderBase) return fail("truncated header");
    uint8_t head[kHeaderBase];
    if (!file->read(0, head, sizeof head)) return fail("short header read");
    if (std::memcmp(head + kOffMagic, "AMB1", 4) != 0) return fail("magic");
    const auto version = get32(head + kOffVersion);
    if (version != kBlobVersion && version != kSnapshotBlobVersion) return fail("version");
    if (!hex_ish(reinterpret_cast<const char*>(head + kOffRevision), 64)) return fail("revision text");
    if (!hex_ish(reinterpret_cast<const char*>(head + kOffPackId), 64)) return fail("pack-id text");
    const std::string revision(reinterpret_cast<const char*>(head + kOffRevision), 64);
    if (!sealed_stream_core_revision(revision) && revision != AMR_ATT22_CACHE_REVISION)
        return fail("core revision");
    if (std::memcmp(head + kOffPackId, context.pack_id.data(), 64) != 0) return fail("pack id");
    const uint32_t export_count = get32(head + kOffExportCount);
    const uint32_t index_bytes = get32(head + kOffIndexBytes);
    const uint32_t block_count = get32(head + kOffBlockCount);
    const uint32_t header_bytes = get32(head + kOffHeaderBytes);
    const uint64_t file_bytes = get32(head + kOffFileBytes);
    const uint64_t source_size = get64(head + kOffSourceSize);
    if (get32(head + kOffSectionCount) != uint32_t(kBlobSections)) return fail("section count");
    if (block_count == 0 || block_count > kMaxBlocks) return fail("block count");
    if (header_bytes != kHeaderBase + size_t(block_count) * kBlockDesc) return fail("header size");
    if (file_bytes != size) return fail("file size");
    if (source_size != package_bytes) return fail("package size");
    auto blob = std::unique_ptr<BodyBlob>(new BodyBlob(context));
    blob->name_ = name;
    blob->path_ = path;
    blob->package_bytes_ = package_bytes;
    blob->file_bytes_ = file_bytes;
    blob->export_count_ = export_count;
    blob->index_bytes_ = index_bytes;
    blob->version_ = version;
    blob->header_bytes_ = header_bytes;
    blob->source_size_ = source_size;
    blob->source_crc_ = get32(head + kOffSourceCrc);
    blob->file_ = std::move(file);
    // The block table: one descriptor per 64 KiB raw block, in file order.
    const size_t table_bytes = size_t(block_count) * kBlockDesc;
    if (header_bytes > file_bytes) return fail("block table");
    std::unique_ptr<uint8_t[]> table(new uint8_t[table_bytes]);
    if (!blob->file_->read(uint64_t(kHeaderBase), table.get(), table_bytes))
        return fail("block table");
    blob->blocks_.resize(block_count);
    uint64_t stored_total = 0;
    for (uint32_t b = 0; b < block_count; ++b) {
        Block& blk = blob->blocks_[b];
        const auto* desc = table.get() + size_t(b) * kBlockDesc;
        blk.raw = get32(desc);
        blk.stored = get32(desc + 4);
        blk.crc = get32(desc + 8);
        if (blk.raw == 0 || blk.raw > kBlobBlockBytes || blk.stored == 0 || blk.stored > blk.raw)
            return fail("block table");
        stored_total += blk.stored;
    }
    if (uint64_t(header_bytes) + stored_total != file_bytes) return fail("block total");
    // The header CRC covers the identity fields and the block table, so a card
    // error in either is caught before a section is decoded.
    {
        const uint32_t want = get32(head + kOffHeaderCrc);
        std::memset(head + kOffHeaderCrc, 0, 4);
        const uint32_t seed = body_blob_crc32(head, sizeof head);
        if (body_blob_crc32(table.get(), table_bytes, seed) != want) return fail("header crc");
    }
    // Sections: contiguous blocks, one stored run each, raw sums exact.
    uint32_t expect_block = 0;
    uint32_t expect_off = header_bytes;
    for (int s = 0; s < kBlobSections; ++s) {
        const uint8_t* desc = head + kOffSections + size_t(s) * kSectionDesc;
        Section& sec = blob->sections_[s];
        sec.raw_len = get32(desc);
        sec.nblocks = get32(desc + 4);
        sec.ncomp = get32(desc + 8);
        sec.first_block = get32(desc + 12);
        sec.payload_off = get32(desc + 16);
        if (sec.raw_len > kMaxSectionRaw) return fail("section size");
        if (sec.nblocks != (sec.raw_len + kBlobBlockBytes - 1) / kBlobBlockBytes)
            return fail("section blocks");
        if (sec.first_block != expect_block) return fail("section order");
        if (sec.nblocks > block_count - expect_block) return fail("block coverage");
        if (sec.payload_off != expect_off) return fail("section offset");
        uint64_t raw = 0, stored = 0;
        for (uint32_t b = 0; b < sec.nblocks; ++b) {
            raw += blob->blocks_[sec.first_block + b].raw;
            stored += blob->blocks_[sec.first_block + b].stored;
        }
        if (raw != sec.raw_len || stored != sec.ncomp) return fail("section total");
        expect_block += sec.nblocks;
        expect_off += sec.ncomp;
    }
    if (expect_block != block_count) return fail("block coverage");
    // A package with no exports has no index; otherwise it must fit inside
    // section 0 with at least one table byte before it.
    if (blob->index_bytes_ > blob->sections_[0].raw_len) return fail("index size");
    if (blob->index_bytes_ && blob->index_bytes_ >= blob->sections_[0].raw_len)
        return fail("index size");
    // Section 0 is needed by the caller at once: the tables come from it.
    if (!blob->decode_section(0)) return fail("tables");
    if (blob->snapshot()) {
        size_t bytes = 0;
        const auto* data = blob->tables(&bytes);
        if (export_count != uint32_t(package.summary().export_count))
            return fail("WSN1 count");
        if (!data || !wsn::valid(package, data, bytes)) return fail("WSN1 header");
    }
    ++counters.used;
    return blob;
}

BodyBlob::~BodyBlob() = default;

void BodyBlob::use_context(PackageLoadContext& context) {
    context_ = &context;
    if (file_) file_->use_context(context);
}

bool BodyBlob::decode_section(int index) {
    if (index < 0 || index >= kBlobSections) return false;
    Section& sec = sections_[index];
    if (sec.decoded) return true;
    // A corrupt block is final: without this, a damaged section would be
    // re-read and re-checked for every one of the 30,160 export bodies.
    if (sec.failed) return false;
    if (!file_ || sec.ncomp == 0) return false;
    auto& counters = context_->blobs;
    const auto now = context_->profile ? perf::now_us : perf::cpu_now_us;
    // All blocks satisfy stored <= raw, so equal totals imply a verbatim
    // section. Read those directly into their final storage. Compressed input
    // is completely overwritten by read() before any byte is inspected.
    std::unique_ptr<uint8_t[]> packed;
    if (sec.ncomp == sec.raw_len) sec.data.resize(sec.raw_len);
    else packed.reset(new uint8_t[sec.ncomp]);
    uint8_t* stored = packed ? packed.get() : sec.data.data();
    const uint64_t t_read = now();
    bool retryable = false;
    if (!file_->read(uint64_t(sec.payload_off), stored, sec.ncomp, nullptr, 0, &retryable)) {
        // Give a parked stream one more chance on the next request. Never
        // read a bad sector again for every export in the same section.
        sec.failed = !retryable || ++sec.open_failures >= 2;
        const int reason = errno;
        note_miss(counters, name_, std::string("section ") + body_blob_section_name(index) +
                  " read " + file_->io_error());
        errno = reason;
        return false;
    }
    counters.read_us[index] += now() - t_read;
    ArrivalZone decompress(ArrivalPhase::Decompress);
    const uint64_t t_decode = now();
    sec.data.resize(sec.raw_len);
    size_t at = 0;
    uint32_t raw_off = 0;
    for (uint32_t b = 0; b < sec.nblocks; ++b) {
        const Block& blk = blocks_[sec.first_block + b];
        // Each block is checked as it is decoded, so a damaged file never
        // serves a byte to a parser and no second pass over the payload is
        // needed. `stored == raw` is a block LZ4 could not shrink.
        if (body_blob_crc32(stored + at, blk.stored) != blk.crc) {
            sec.failed = true;
            note_miss(counters, name_, std::string("section ") + body_blob_section_name(index) + " crc");
            return false;
        }
        if (blk.stored == blk.raw) {
            if (packed) std::memcpy(sec.data.data() + raw_off, stored + at, blk.raw);
        } else if (!lz4_block_decode(stored + at, blk.stored, sec.data.data() + raw_off,
                                     blk.raw)) {
            sec.failed = true;
            note_miss(counters, name_, std::string("section ") + body_blob_section_name(index) + " codec");
            return false;
        }
        at += blk.stored;
        raw_off += blk.raw;
    }
    if (raw_off != sec.raw_len) return false;
    counters.decode_us[index] += now() - t_decode;
    sec.decoded = true;
    ++counters.sections[index];
    ++counters.reads[index];
    counters.stored[index] += sec.ncomp;
    counters.raw[index] += sec.raw_len;
    return true;
}

bool BodyBlob::bind(const std::vector<ExportEntry>& exports, std::string* why) {
    auto fail = [&](const char* text) {
        entries_.clear();
        note_miss(context_->blobs, name_, text);
        if (why) *why = text;
        return false;
    };
    if (exports.size() != export_count_) return fail("export count");
    if (!sections_[0].decoded) return fail("tables");
    const std::vector<uint8_t>& raw = sections_[0].data;
    size_t at = raw.size() - index_bytes_;
    entries_.assign(exports.size(), Entry{});
    uint64_t s1 = 0, s2 = 0;
    for (size_t e = 0; e < exports.size(); ++e) {
        uint64_t value = 0;
        if (!read_varint(raw, &at, &value)) return fail("index");
        Entry& en = entries_[e];
        if (value == 0) continue;
        if (value == 1) {
            en.section = 1;
            en.offset = uint32_t(s1);
            en.length = uint32_t(exports[e].serial_size > 0 ? exports[e].serial_size : 0);
            s1 += en.length;
        } else {
            en.section = 2;
            en.offset = uint32_t(s2);
            en.length = uint32_t(value - 1);
            s2 += en.length;
        }
    }
    if (at != raw.size()) return fail("index length");
    if (s1 != sections_[1].raw_len) return fail("field bytes");
    if (s2 != sections_[2].raw_len) return fail("prefix bytes");
    return true;
}

const uint8_t* BodyBlob::tables(size_t* bytes) const {
    if (!sections_[0].decoded) {
        if (bytes) *bytes = 0;
        return nullptr;
    }
    if (bytes) *bytes = size_t(sections_[0].raw_len) - index_bytes_;
    return sections_[0].data.data();
}

bool BodyBlob::body(size_t e, const uint8_t** data, uint32_t* bytes) const {
    if (e >= entries_.size()) return false;
    const Entry& en = entries_[e];
    if (en.section != 1 && en.section != 2) return false;
    BodyBlob* self = const_cast<BodyBlob*>(this);
    if (!self->decode_section(int(en.section))) return false;
    const std::vector<uint8_t>& raw = sections_[en.section].data;
    if (uint64_t(en.offset) + en.length > raw.size()) return false;
    if (data) *data = raw.data() + en.offset;
    if (bytes) *bytes = en.length;
    ++context_->blobs.bodies;
    context_->blobs.body_bytes += en.length;
    return true;
}

int BodyBlob::section_of(size_t e) const {
    return e < entries_.size() ? int(entries_[e].section) : 0;
}

void BodyBlob::release_tables() {
    auto& sec = sections_[0];
    std::vector<uint8_t> keys;
    if (snapshot() && sec.decoded) {
        const auto* first = sec.data.data() + sizeof(wsn::Header);
        keys.assign(first, first + sizeof(wsn::PathKey) * export_count_);
    }
    keys.swap(sec.data);
    sec.decoded = false;
}

std::vector<uint8_t> BodyBlob::take_path_keys() {
    std::vector<uint8_t> keys;
    if (snapshot() && !sections_[0].decoded) keys.swap(sections_[0].data);
    return keys;
}

void BodyBlob::release() {
    file_.reset();  // Drop the stdio buffer with the decoded bodies.
    for (Section& sec : sections_) {
        std::vector<uint8_t>().swap(sec.data);
        sec.decoded = false;
    }
}

uint64_t BodyBlob::resident() const {
    uint64_t n = header_bytes_ + blocks_.capacity() * sizeof(Block) +
                 entries_.capacity() * sizeof(Entry);
    for (const Section& sec : sections_) n += sec.data.capacity();
    return n;
}

uint64_t BodyBlob::stored_bytes() const {
    uint64_t n = 0;
    for (const Section& sec : sections_) n += sec.ncomp;
    return n;
}

uint64_t BodyBlob::raw_bytes() const {
    uint64_t n = 0;
    for (const Section& sec : sections_) n += sec.raw_len;
    return n;
}

}  // namespace amr
