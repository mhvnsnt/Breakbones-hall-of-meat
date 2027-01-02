// Offline-expanded UE3 packages: console v690 BE and GOG v536/43 LE.
// Reads the summary, name, import and export maps.
// Object bodies are parsed by the linker and by instantiation.
//
// Bodies come from one of two loaders:
//   kWhole   keeps the file image in memory (the pre-streaming path, kept for
//            comparison and used by tests that build a package in memory).
//   kStream  reads the summary and the three tables at open, then each export
//            body the first time a parser asks for it. A field body (class,
//            function, state, struct, enum, const, property) is read whole:
//            the linker parses it to its end. An instance body is read only up
//            to the end of its tagged property list; the cooked native data
//            after it (texture pixels, sound data, mesh data, animation
//            curves) is never touched by the runtime, so it stays on disk.
#pragma once

#include <array>
#include <atomic>
#include <mutex>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <unordered_map>

#include "file_version.h"
#include "names.h"
#include "stream.h"

struct ZSTD_CCtx_s;
struct ZSTD_DCtx_s;

namespace amr {

class BodyBlob;
struct Object;
struct Vec3;
struct PackageLoadContext;
PackageLoadContext& owner_package_context();

constexpr uint32_t kPackageTag = 0x9E2A83C1u;
constexpr int kSupportedVersion = 690;

// Object flags, high and low 32-bit halves of UE3's 64-bit EObjectFlags.
constexpr uint64_t RF_PendingKill = 0x2000000000000000ull;
constexpr uint64_t RF_Native = 0x0400000000000000ull;
constexpr uint64_t RF_ClassDefaultObject = 0x0000000000000200ull;
constexpr uint64_t RF_ArchetypeObject = 0x0000000000000400ull;
constexpr uint64_t RF_HasStack = 0x0200000000000000ull;

struct PackageSummary {
    int version = 0;
    int licensee = 0;
    bool is_me() const { return version == 536 && licensee == 43; }
    bool big_endian() const { return !is_me(); }
    bool has_state_frame(uint64_t flags) const {
        // Both TpSystem defaults carry HasStack but consist of NetIndex and None.
        return (flags & RF_HasStack) && !(is_me() && (flags & RF_ClassDefaultObject));
    }
    size_t latent_bytes() const { return is_me() ? 4 : 2; }
    size_t bool_tag_bytes() const { return is_me() ? 4 : 1; }
    uint8_t read_bool_tag(Reader& r) const { return is_me() ? r.u32() != 0 : r.u8(); }
    int32_t header_size = 0;
    std::string folder;
    uint32_t package_flags = 0;
    int32_t name_count = 0, name_offset = 0;
    int32_t export_count = 0, export_offset = 0;
    int32_t import_count = 0, import_offset = 0;
    int32_t depends_offset = 0;
    int32_t engine_version = 0;
    int32_t cooker_version = 0;
    uint32_t compression_flags = 0;
    std::array<uint8_t, 16> guid{};
};

struct ImportEntry {
    Name class_package;
    Name class_name;
    int32_t outer = 0;  // package index: >0 export+1, <0 -(import+1), 0 none
    Name name;
};

struct ExportEntry {
    int32_t class_index = 0;
    int32_t super_index = 0;
    int32_t outer = 0;
    Name name;
    int32_t archetype = 0;
    uint64_t object_flags = 0;
    int32_t serial_size = 0;
    int32_t serial_offset = 0;
    uint32_t export_flags = 0;

    bool forced_export() const { return (export_flags & 1u) != 0; }
};

// One open package file, read at explicit offsets. stdio is enough on both
// targets: the host libc and the Vita's newlib on top of SceIofilemgr both
// implement fopen/fseek/fread on the paths the app uses.
// Console I/O totals: the bytes actually read from the card (a readahead
// window can read more than the served bytes) and the number of reads.
uint64_t package_disk_bytes();
uint64_t package_disk_reads();

// Read accounting for one interval of the run (a startup phase, the collision
// decode, ...). The same code path runs on the host and the Vita, so the
// counts are the ones the next console log reports; only read_us differs in
// meaning (host page cache against the card) because it times the same calls.
// `reads`, `disk_bytes` and `hist` are what the card actually served (readahead
// included), `served_bytes` is what the parsers asked for, and the difference
// is the readahead slack.
struct IoCounters {
    uint64_t requests = 0;      // PackageFile::read() calls
    uint64_t reads = 0;         // card reads issued (one fread each)
    uint64_t seeks = 0;         // PackageFile repositioning calls after open
    uint64_t disk_bytes = 0;
    uint64_t served_bytes = 0;
    uint64_t window_hits = 0;   // requests served from the readahead window
    uint64_t jump_reads = 0;    // a pull that did not continue the window
    uint64_t hist[8] = {};      // card reads by size, see kIoHistLabels
    uint64_t read_us = 0;       // physical seek/read wall time
    uint64_t max_us = 0;       // longest owner read since begin_tick_io
    char max_file[80]{};
    uint64_t native_reopens = 0; // attempts to reopen a released native export
};
extern const char* const kIoHistLabels[8];
IoCounters io_counters();
IoCounters begin_tick_io();
void package_account_read(IoCounters& io, size_t bytes, uint64_t read_us, const char* file);
IoCounters io_delta(const IoCounters& before);
std::vector<std::string> take_native_export_errors();
// "4K:17 64K:340" - only the non-empty buckets.
std::string io_histogram(const IoCounters& c);

// Per-body accounting for export bodies asked for by export_reader(): a field
// body (or an instance whose tag list would not walk) is read whole, an
// instance body keeps only its tagged prefix.
struct BodyIoCounters {
    uint64_t prefix_reads = 0;
    uint64_t prefix_bytes = 0;
    uint64_t prefix_serial = 0;  // serialised size of those bodies
    uint64_t whole_reads = 0;
    uint64_t whole_bytes = 0;
};
BodyIoCounters body_io_counters();
BodyIoCounters body_io_delta(const BodyIoCounters& before);

// Readahead geometry of the package loader: `window` is the size of one card
// read pulled for a body prefix, `block` the smaller pull that follows a jump
// (its bytes serve the scan's first steps; the next step of a long body turns
// into a window). Defaults are in package.cpp; the Vita app sets the window
// from run.cfg's `read_window <KiB>` so one console launch can A/B it, and the
// block follows at window/16 (256 B floor). Both are clamped.
void package_read_window(size_t window_bytes);
size_t package_read_window_bytes();
size_t package_read_block_bytes();

// Process-wide, including AMB streams and all loader contexts.
struct PackageFileCounts {
    size_t live_open_files = 0;
    size_t peak_open_files = 0;
};

class PackageFile {
public:
    static std::unique_ptr<PackageFile> open(const std::string& path, std::string* error,
                                             PackageLoadContext& context = owner_package_context());
    void use_context(PackageLoadContext& context) { context_ = &context; }
    static PackageFileCounts counts();
    ~PackageFile();
    const std::string& io_error() const { return io_error_; }
#ifdef AMR_TEST_SWITCHES
    static thread_local void (*before_disk_read)();
    struct TestHooks {
        bool (*stat_file)(const std::string&, FileVersion&) = nullptr;
        std::FILE* (*open_file)(const std::string&) = nullptr;
        size_t (*read_file)(void*, size_t, std::FILE*, const std::string&) = nullptr;
        void (*close_file)(std::FILE*) = nullptr;
        void (*before_wait)() = nullptr;
    };
    static thread_local TestHooks hooks;
    static size_t reserved_for_test();
    static void wake_waiters_for_test();
    static std::mutex& pool_lock_for_test();
    friend struct PackageFileTest;
#endif
    PackageFile(const PackageFile&) = delete;
    PackageFile& operator=(const PackageFile&) = delete;

    uint64_t size() const { return size_; }
    // Taken before the open. All zero when the file system has no answer.
    const FileVersion& version() const { return version_; }
    // Bytes handed to the caller so far, including a read that came up short.
    uint64_t bytes_read() const { return read_; }
    // Bytes actually read from the card (a readahead window reads ahead of the
    // served bytes, so the console's I/O total is visible separately).
    uint64_t bytes_disk() const { return disk_; }
    // Reads exactly n bytes at offset into dst. False on a short read.
    bool read(uint64_t offset, void* dst, size_t n);

private:
    friend class Package;
    friend class BodyBlob;
    explicit PackageFile(PackageLoadContext& context) : context_(&context) {}
    PackageLoadContext* context_;
    std::string filename_;
    std::string path_;
    void park();
    struct Pin;
    std::mutex file_lock_;
    std::string io_error_;
    std::atomic<uint64_t> last_use_{0};
    unsigned pins_ = 0;  // pool lock only
    bool fail(int reason, std::string* error);
    bool open_locked(std::string* error, bool* retryable = nullptr);
    bool read(uint64_t offset, void* dst, size_t n, const ExportEntry* run, size_t count,
              bool* retryable = nullptr);
    size_t read_disk(uint64_t offset, void* dst, size_t n);
    std::atomic<std::FILE*> file_{nullptr};
    uint64_t cursor_ = UINT64_MAX;  // stdio position, unknown after a failed seek or read
    uint64_t size_ = 0;
    FileVersion version_{};
    uint64_t read_ = 0;
    uint64_t disk_ = 0;
    // Readahead window. The streamed loader asks for many small, mostly
    // increasing export bodies; one card read per fread is far slower than a
    // sequential 64 KiB read. Served bytes count in read_, the disk bytes in
    // disk_, so the run's counters keep their meaning.
    std::vector<uint8_t> window_;
    uint64_t window_off_ = 0;
    size_t window_len_ = 0;
};

class Package;

// ANP1 stores exactly the bytes retained by the native decoder. The shared
// file belongs to the base install. Each chapter binds its own stamp to the
// shared packages by digest of their animation exports (UPK offsets may move
// when unrelated texture bodies are stripped).
class AnimationPack {
public:
    using Digest = std::array<uint8_t, 32>;
    static constexpr unsigned shared_count = 3;
    static constexpr size_t max_rows = 8192, window_bytes = 128 * 1024;
    struct Header {
        char magic[4] = {'A','N','P','1'};
        uint32_t shared = 0, count = 0, crc = 0;
        char stamp[64]{}, revision[64]{};
        Digest common[shared_count]{};
    };
    struct Row {
        uint64_t package;
        uint32_t index, size, omitted, start, offset, stored, crc, mesh;
        bool operator<(const Row& b) const {
            return package != b.package ? package < b.package : index < b.index;
        }
    };
    static_assert(sizeof(Header) == 240 && sizeof(Row) == 40);
    static unsigned common_index(const std::string& name);
    static uint64_t key(const std::string& name);
    static uint32_t checksum(Header header, const std::vector<Row>& rows);
    bool open(const std::string& plain, bool shared);
    bool retain(Package& package, size_t index, bool sequence, const AnimationPack& chapter);
    unsigned hits = 0, reads = 0, seeks = 0;
    size_t buffer_bytes() const { return rows_.capacity() * sizeof(Row) + window_.capacity(); }
private:
    std::unique_ptr<std::FILE, decltype(&std::fclose)> file_{nullptr, &std::fclose};
    Header header_{};
    std::vector<Row> rows_;
    std::vector<uint8_t> window_;
    uint32_t begin_ = 0, end_ = 0, length_ = 0;
    bool fetch(const Row& row, std::vector<uint8_t>& bytes);
};

class NativeExportEncoder {
public:
    NativeExportEncoder() = default;
    AnimationPack *shared = nullptr, *chapter = nullptr;  // borrowed for startup only
    ~NativeExportEncoder();
    NativeExportEncoder(const NativeExportEncoder&) = delete;
    NativeExportEncoder& operator=(const NativeExportEncoder&) = delete;

private:
    friend class Package;
    void compress_if_smaller(std::vector<uint8_t>& bytes, int level);
    ZSTD_CCtx_s* context_ = nullptr;
    std::vector<uint8_t> scratch_;
};

class Linker;

// Look for the class World in every package again for each level that arrives, as before:
// ME_SOURCES_SLOW=1 on the host, sources_slow.flag on the console.
extern bool sources_slow;

class Package {
    friend class AnimationPack;
    friend struct CollisionAssetCache;
    std::shared_ptr<struct CollisionAssetCache> collision_assets_;
    // The small native bounds survive release_bytes and die with the package.
    std::unordered_map<size_t, std::optional<std::array<float, 6>>> static_mesh_bounds_;
    // Immutable model-local bounds for actor brushes in manifest-managed packages.
    std::unordered_map<size_t, std::array<float, 7>> actor_brush_bounds_;
    friend void capture_actor_brush_bounds(Object*);
    friend const std::array<float, 7>* retained_actor_brush_bounds(const Object*);
    // First-material references are package indices, not pointers into an
    // independently unloadable package. They survive release_bytes.
    struct TraceMeshRefs {
        int32_t body = 0;
        bool wide_indices = false;
        std::vector<int32_t> sections;
        std::vector<uint16_t> triangle_sections;
    };
    std::unordered_map<size_t, TraceMeshRefs> trace_mesh_refs_;
    friend void retain_static_mesh_trace_data(Object*);
    friend Object* static_mesh_trace_body(Linker&, Object*);
    friend size_t static_mesh_trace_slots(Object*);
    friend bool static_mesh_may_use_wide_indices(Object*);
    friend int32_t static_mesh_trace_section(Object*, int32_t);
    friend Object* static_mesh_trace_slot(Linker&, Object*, size_t);
    friend bool cached_static_mesh_bounds(const Object*, Vec3&, Vec3&);
    friend bool collision_static_mesh_bounds(Object*, Vec3&, Vec3&);
public:
    enum class Mode { kWhole, kStream };

    ~Package();

    // Mode load_file() uses when the caller does not name one. The environment
    // variable AMR_PACKAGE_MODE=whole|stream overrides the default (stream),
    // so host tools that only call load_file() can be run both ways.
    static Mode default_mode();
    static const char* mode_name(Mode m);

    // Takes ownership of the bytes. Returns nullptr and sets *error on failure.
    static std::unique_ptr<Package> load(const std::string& name, std::vector<uint8_t> bytes,
                                         std::string* error);
    static std::unique_ptr<Package> load_file(const std::string& path, std::string* error);
    static std::unique_ptr<Package> load_file(const std::string& path, Mode mode,
                                              std::string* error);

    static std::unique_ptr<Package> load_stream(const std::string& path, std::string* error,
                                                PackageLoadContext& context);

    const std::string& source_path() const { return source_path_; }
    // The file that supplied this image, kept after a release. All zero for an
    // image from memory.
    const FileVersion& source_version() const { return source_version_; }
    const std::string& name() const { return name_; }
    Name fname() const { return fname_; }
    const PackageSummary& summary() const { return summary_; }
    const std::vector<Name>& name_map() const { return names_; }
    const std::vector<ImportEntry>& imports() const { return imports_; }
    const std::vector<ExportEntry>& exports() const { return exports_; }
    // Is this the file of a level: does it hold an object of the class World? The tables stay as they were read, so the
    // answer is kept. `rows` counts what had to be read for it.
    bool holds_level(uint64_t* rows = nullptr) const;
    const std::vector<uint8_t>& bytes() const { return bytes_; }
    Mode mode() const { return mode_; }

    struct PreparedTag {
        Name name, type;
        int32_t size = 0, array_index = 0;
        uint8_t boolean = 0;
        size_t value_offset = 0;
    };
    // Worker-only scan into private storage. References are still package-local
    // indices in the immutable body arena; no live object/name pointer is stored.
    bool prepare_tags(std::string* error, size_t budget);
    void adopt_prepared();
    // A body-only worker does not build the optional tag index. Keep its
    // context alive until the last package-local name has been rebound.
    struct NameTransfer {
        size_t next = 0;
        std::vector<uint32_t> ids;
        std::string key;  // The lower case of the last name.
    };
    bool transfer_names(NameTransfer& transfer, unsigned& units);
    const PreparedTag* prepared_tag(const uint8_t* address) const;

    // A reader positioned over one export's serialized body. In kStream mode
    // the body is read on the first call; the reader stays valid as long as the
    // package holds the cached body (until release_bytes()). size() is always
    // the full serial size; loaded() may be less because the cooked native tail
    // was not read, and reads past it fail instead of touching stale bytes.
    Reader export_reader(size_t export_index) const;

    // Releases cached bodies and the blob stream. The raw package stream
    // stays available until eviction or rest. A later cold
    // export_reader (the collision build reads the cooked native tails) re-reads
    // the body into the one parser scratch buffer instead of a per-export
    // arena. Only one reader may be alive at a time after this call.
    void release_bodies();
    // The body cache of a package whose objects are complete. It keeps the bodies of
    // these exports and frees the others. The file remains readable, so a body that nobody
    // foresaw is still read, from the card, and late_bodies() counts it.
    void keep_bodies(const std::vector<size_t>& exports);
    // One line for each such body. Null when nobody looks.
    static void (*late_body)(const Package& package, size_t export_index);
    uint32_t late_bodies() const { return late_bodies_; }

    // Releases the file image and cached body prefixes and closes the file.
    // Retained native exports, the maps and the linker's own copies survive.
    // The read accounting (file_bytes_read) keeps its value after release.
    void release_bytes();

    // For a package of which little is read, seldom: closes the file and drops the cached bodies, also after
    // release_bytes(). wake() opens it again, and says no when it is not the same file any more. read_range() wakes a
    // package that rests; export_reader() needs a wake() before, and again a rest() after.
    void rest();
    bool wake() const;

    // Read accounting for the loader. `export_bytes_read` is the serialised
    // size of every export whose body was asked for at least once;
    // `export_body_bytes_used` is how far into those bodies the parsers
    // actually reached (available when read stats are on).
    static void set_read_stats(bool on);
    static bool read_stats();
    bool has_activation_bundle() const { return activation_bundle_; }
    size_t export_read_count(size_t export_index) const;  // calls, capped at 255
    size_t exports_read() const;                          // distinct exports opened
    uint64_t export_bytes_read() const;
    uint64_t export_bytes_total() const;
    uint64_t export_body_bytes_used() const;
    // Bytes of one export body that are resident (kWhole: the serialised size).
    size_t body_bytes_loaded(size_t export_index) const;
    // How far the parse into that body reached (needs read stats).
    size_t export_body_bytes_used(size_t export_index) const;
    // True when a parse asked for bytes past the loaded prefix (streaming).
    bool export_overrun(size_t export_index) const;
    // Bytes fetched from the file: the whole image in kWhole mode, the summary,
    // tables and every body prefix in kStream mode.
    uint64_t file_bytes_read() const;
    uint64_t file_size() const { return file_size_; }
    uint64_t table_bytes_read() const { return table_bytes_; }
    const std::string& io_error() const { return io_error_; }

    // Resident bytes this package holds, by storage: the whole image (kWhole),
    // the name/import/export maps, the exported body prefixes and the one
    // parser scratch buffer. Counters for the memory report.
    struct Memory {
        uint64_t image = 0;
        uint64_t tables = 0;
        uint64_t bodies = 0;
        uint64_t body_slots = 0;
        uint64_t scratch = 0;
        uint64_t prepared = 0; // header-map nodes/buckets, conservative accounting
        uint64_t blob = 0;  // decoded AMB1 sections, header, index
        uint64_t retained_native = 0;
        uint64_t total() const {
            return image + tables + bodies + body_slots + scratch + blob + prepared + retained_native;
        }
    };
    Memory memory() const;

    // Reads n bytes at an absolute package-file offset. Works for both loaders:
    // from the resident image in kWhole mode, from the file in kStream mode.
    // Used by texture.cpp to fetch the cooked native tail and inline mip data.
    bool read_range(uint64_t offset, void* dst, size_t n) const;

    // Optional reader-side copies. Only the live animation selection promotes
    // a candidate to a retained export. Other candidates leave at publication.
    struct StageMisses { uint64_t count = 0, bytes = 0; };
    size_t stage_native_assets(size_t budget, StageMisses* skipped = nullptr);
    bool promote_native_asset(size_t index);
    void discard_staged_assets();

    // Keep an export's cooked bytes for first use after release_bytes().
    // A native read consumes the retained bytes.
    bool retain_native_export(size_t index, std::string* error = nullptr,
                              NativeExportEncoder* encoder = nullptr);
    // Store the native bytes of an animation whose tagged properties are linked.
    bool retain_native_tail(size_t index, std::vector<uint8_t> cooked, size_t tail,
                            NativeExportEncoder* encoder = nullptr);
    size_t retained_native_export_bytes(size_t index) const;
    // The first `size` bytes of a retained export, which stays retained.
    bool peek_native_export(size_t index, size_t size, std::vector<uint8_t>& bytes) const;
    // The retained bytes as they are stored, for a decode on another thread. They stay retained, and stay valid
    // as long as somebody holds them. Compressed when they are fewer than `size`.
    struct KeptExport {
        std::shared_ptr<const std::vector<uint8_t>> bytes;
        size_t size = 0, omitted_prefix = 0;
        size_t native_start = 0;  // where the native data of a mesh begins, 0 if nobody looked
    };
    KeptExport share_native_export(size_t index) const;
    // The export is in use now, decoded from shared bytes. This ends its retention, as a full read does.
    void drop_native_export(size_t index) const;
    // Reads one export into caller-owned memory. Released packages only serve
    // retained data and report misses through the scenario's script-error gate.
    bool read_native_export(size_t index, std::vector<uint8_t>& bytes,
                            std::string* error = nullptr, size_t* omitted_prefix = nullptr) const;
    void report_native_export_error(size_t index, const char* reason) const;
    bool released() const { return released_; }

    // Reads an on-disk FName (int32 index into this package's name map, int32 number).
    Name read_name(Reader& r) const;
    // Name of the object a package index points at (export or import), "None" for 0.
    Name index_name(int32_t package_index) const;
    int32_t index_outer(int32_t package_index) const;
    // Dotted path "Outer.Name" built from the outer chain inside this package,
    // with the package name first for exports.
    std::string path_of(int32_t package_index) const;
    std::string class_name_of_export(size_t export_index) const;

    // The bytes open_stream() reads for the name/import/export tables: from the
    // lowest table offset to the first section above the last table (or the end
    // of the file). The AMB1 cook writes exactly these bytes as section 0, so
    // the blob and the file path hand parse_maps the same input.
    static void table_region(uint64_t file_size, const PackageSummary& s, uint64_t* base,
                             uint64_t* end);

    // Cook support (host): the bytes body() would serve for export e, i.e. the
    // whole serial body of a field (or of an instance whose tagged list does
    // not walk) or the instance prefix the loader's scan found. *whole says
    // which of the two, so the cook can put them in the right section.
    bool cook_activation(std::vector<uint8_t>* raw, std::string* error) const;
    bool cooked_body(size_t e, std::vector<uint8_t>* bytes, bool* whole) const;

    // AMB1 state: the cooked body blob serving this package's tables and bodies,
    // or null when the package takes the file path (no blob, identity mismatch,
    // a corrupt section or a released cache). See body_blob.h.
    bool has_body_blob() const { return blob_ != nullptr; }
    const BodyBlob* body_blob() const { return blob_.get(); }

private:
    explicit Package(PackageLoadContext& context);
    PackageLoadContext* context_;
    NameTable& name_table() const;

    enum class MapStatus { kOk, kTruncated, kInvalid };

    // A cached export body: pointer into an arena block and the bytes kept.
    struct BodyRef {
        const uint8_t* data = nullptr;
        uint32_t size = 0;
    };

    static std::unique_ptr<Package> open_stream_raw(const std::string& name, const std::string& path,
                                                    std::string* error, PackageLoadContext& context);
    static std::unique_ptr<Package> open_stream(const std::string& name, const std::string& path,
                                                std::string* error, PackageLoadContext& context);
    bool load_activation(std::string* error);
    MapStatus parse_maps(Reader& r, uint64_t base, int32_t limit, std::string* error,
                         const uint8_t* columns = nullptr);
    const BodyRef& body(size_t export_index) const;
    bool read_export_bytes(size_t e, size_t offset, void* dst, size_t n) const;
    // Copies n bytes into the body arena and returns their stable address.
    const uint8_t* arena_store(const uint8_t* src, size_t n) const;
    // Keeps the fread total before release_bytes() drops the file handle.
    void remember_bytes_read();
    // Reads the prefix of an instance body up to the end of its tagged
    // property list and returns false when it has to be read whole.
    bool read_instance_prefix(size_t export_index, std::vector<uint8_t>* bytes) const;
    // True when the export's class is one of the field meta-classes, whose
    // bodies the linker parses from the first byte to the last.
    bool export_is_field(size_t export_index) const;

    std::unordered_map<const uint8_t*, PreparedTag> prepared_tags_;
    friend class Linker;
    friend class AsyncPackageLoader;
    size_t link_slot_ = SIZE_MAX;
    std::string name_;
    Name fname_;
    PackageSummary summary_;
    std::vector<uint8_t> bytes_;
    std::vector<Name> names_;
    // IDs in this package's current NameTable, not the process singleton.
    using TagTypeIds = std::array<uint32_t, 14>;
    mutable std::optional<TagTypeIds> tag_types_;
    std::vector<ImportEntry> imports_;
    std::vector<ExportEntry> exports_;
    mutable std::optional<bool> holds_level_;
    struct RetainedNativeExport {
        explicit RetainedNativeExport(std::vector<uint8_t> stored, size_t omitted = 0)
            : bytes(std::make_shared<std::vector<uint8_t>>(std::move(stored))), omitted_prefix(omitted) {}
        std::shared_ptr<std::vector<uint8_t>> bytes;
        size_t omitted_prefix = 0, native_start = 0;
    };
    // Reads the tagged properties of a whole body. 0 if they have no end.
    size_t native_start(size_t index, const std::vector<uint8_t>& body) const;
    mutable std::unordered_map<size_t, RetainedNativeExport> retained_native_exports_;
    struct StagedAssets {
        std::unordered_map<size_t, RetainedNativeExport> candidates;
        std::map<uint64_t, std::vector<uint8_t>> ranges;
    };
    std::unique_ptr<StagedAssets> staged_assets_;
    // Of exports that left and will return from the same file (Linker::HoldNatives).
    std::unordered_map<size_t, RetainedNativeExport> held_natives_;
    Mode mode_ = Mode::kWhole;
    std::string source_path_;
    FileVersion source_version_{};
    uint64_t file_size_ = 0;
    uint64_t table_bytes_ = 0;
    // Bytes handed to fread before release_bytes() closed the file. The read
    // accounting stays readable after the bodies are gone.
    uint64_t released_bytes_read_ = 0;
    bool released_ = false;
    bool resting_ = false;
    bool activation_bundle_ = false;
    mutable std::unique_ptr<PackageFile> file_;
    // The cooked body blob, when this package has one (src/core/body_blob.h).
    std::unique_ptr<BodyBlob> blob_;
    // Bodies read so far, one entry per export. The bytes live in large arena
    // blocks: the heap then sees a few hundred allocations instead of one per
    // export, which keeps releasing them cheap and leaves no long free lists.
    mutable std::vector<BodyRef> bodies_;
    mutable std::vector<std::unique_ptr<uint8_t[]>> body_blocks_;
    mutable size_t body_block_used_ = 0;
    mutable std::vector<uint8_t> scratch_;
    // Capacity of each body block, parallel to body_blocks_.
    mutable std::vector<uint32_t> body_block_bytes_;
    // release_bodies(): later bodies are read into scratch_ only.
    bool bodies_released_ = false;
    bool bodies_kept_ = false;  // keep_bodies() ran
    mutable uint32_t late_bodies_ = 0;
    // Bytes re-read by those later passes. They were already counted when the
    // cache filled, so file_bytes_read() does not add them twice. Only exports
    // that had been read before the release are discounted (reread_known_).
    mutable uint64_t reread_bytes_ = 0;
    mutable std::vector<uint8_t> reread_known_;
    // Per-export access counts and the reach of the parses into each body.
    mutable std::vector<uint8_t> reads_;
    mutable std::vector<ReaderTrace> traces_;
    mutable std::string io_error_;
};

}  // namespace amr
