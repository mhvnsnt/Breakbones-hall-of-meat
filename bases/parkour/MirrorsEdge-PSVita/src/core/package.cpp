#include "core/vfs.h"
#include "arrival_timing.h"
#include "package.h"
#include "package_path.h"
#include "body_blob.h"
#include "world_snapshot.h"
#include "cache_hash.h"
#include "activation_timing.h"

#include "package_load_context.h"
#include <optional>
#include "activation_bundle.h"
#include "native_retention.h"
#include "perf.h"

#include <algorithm>
#include <cerrno>
#include <condition_variable>
#ifdef _WIN32
#include <io.h>
#endif
#include <cstdlib>
#include <zstd.h>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <set>
#include <stdexcept>

namespace amr {

namespace {

// First read of a summary; grown only for a folder string longer than this.
constexpr uint64_t kSummaryBytes = 4096;
// Tag list scan guard, the same order as the parsers' own limits.
constexpr int kTagScanLimit = 100000;
}  // namespace

bool literals_slow = std::getenv("ME_LITERALS_SLOW") != nullptr;

bool names_apart = std::getenv("ME_NAMES_APART") != nullptr;

NameTable& names() {
    static NameTable table;
    return table;
}

PackageLoadContext& owner_package_context() {
    static PackageLoadContext context(names());
    return context;
}

Package::Package(PackageLoadContext& context) : context_(&context) {}

NameTable& Package::name_table() const { return context_->names; }

static bool parse_summary(Reader& r, PackageSummary& s, std::string* err) {
    const bool le = r.size() >= 4 && Reader(r.data(), 4, false).u32() == kPackageTag;
    r = Reader(r.data(), r.size(), !le);
    if (r.u32() != kPackageTag) { *err = "bad package tag"; return false; }
    uint32_t v = r.u32();
    s.version = int(v & 0xFFFF);
    s.licensee = int(v >> 16);
    if (le ? !s.is_me() : s.version != kSupportedVersion) {
        *err = "unsupported package version " + std::to_string(s.version) + "/" +
               std::to_string(s.licensee) + " or byte order";
        return false;
    }
    s.header_size = r.i32();
    s.folder = r.fstring();
    s.package_flags = r.u32();
    s.name_count = r.i32();
    s.name_offset = r.i32();
    s.export_count = r.i32();
    s.export_offset = r.i32();
    s.import_count = r.i32();
    s.import_offset = r.i32();
    s.depends_offset = r.i32();
    if (!s.is_me()) {
        r.skip(4 * 3);  // import/export guid table offset and counts (v623+)
        r.skip(4);      // thumbnail table offset
    }
    r.bytes(s.guid.data(), s.guid.size());
    int32_t gens = r.i32();
    if (gens < 0 || gens > 1024) { *err = "bad generation count"; return false; }
    r.skip(size_t(gens) * 12);
    s.engine_version = r.i32();
    s.cooker_version = r.i32();
    s.compression_flags = r.u32();
    if (!r.ok()) { *err = "truncated summary"; return false; }
    if (s.compression_flags != 0) {
        *err = s.is_me() ? "package is still compressed; run tools/me_unpack.py"
                         : "package is still compressed; run tools/amr_unpack.py";
        return false;
    }
    return true;
}

namespace {
void init_geometry_from_env(PackageLoadContext& context);

// file_lock_ -> pool lock. Never acquire a victim's file_lock_: its stream
// can only be used while pinned. Reservations include streams being closed.
struct PackageStreams {
    std::mutex lock;
    std::condition_variable available;
    std::array<PackageFile*, 24> files{};
    size_t reserved = 0;
    PackageFileCounts counts;
    std::atomic<uint64_t> clock{0};

    void touch(PackageFile* file) {
        auto end = files.begin() + counts.live_open_files;
        auto at = std::find(files.begin(), end, file);
        if (at == end) return;
        std::rotate(at, at + 1, end);
    }

    void remove(PackageFile* file) {
        touch(file);
        files[--counts.live_open_files] = nullptr;
        ++reserved;
    }

    void release_slot() {
        std::lock_guard<std::mutex> guard(lock);
        --reserved;
        available.notify_one();
    }
};

PackageStreams& pool() {
    static auto* streams = new PackageStreams;
    return *streams;
}
}  // namespace

#ifdef AMR_TEST_SWITCHES
thread_local void (*PackageFile::before_disk_read)() = nullptr;
thread_local PackageFile::TestHooks PackageFile::hooks;
size_t PackageFile::reserved_for_test() {
    std::lock_guard<std::mutex> guard(pool().lock);
    return pool().reserved;
}
void PackageFile::wake_waiters_for_test() {
    std::lock_guard<std::mutex> guard(pool().lock);
    pool().available.notify_all();
}
std::mutex& PackageFile::pool_lock_for_test() { return pool().lock; }
#endif

PackageFileCounts PackageFile::counts() {
    auto& streams = pool();
    std::lock_guard<std::mutex> guard(streams.lock);
    return streams.counts;
}

struct PackageFile::Pin {
    PackageFile& owner;
    ~Pin() {
        auto& streams = pool();
        std::lock_guard<std::mutex> guard(streams.lock);
        if (!--owner.pins_) streams.available.notify_one();
    }
};

std::unique_ptr<PackageFile> PackageFile::open(const std::string& path, std::string* error,
                                               PackageLoadContext& context) {
    init_geometry_from_env(context);
    auto pf = std::unique_ptr<PackageFile>(new PackageFile(context));
    pf->path_ = path;
    pf->filename_ = path.substr(path.find_last_of("/\\:") + 1);
    if (!pf->open_locked(error)) return nullptr;
    Pin pin{*pf};
    return pf;
}

bool PackageFile::fail(int reason, std::string* error) {
    if (!reason) reason = EIO;
    io_error_ = "cannot open " + path_ + ": " + std::strerror(reason) +
                " (errno=" + std::to_string(reason) + ")";
    if (error) *error = io_error_;
    errno = reason;
    return false;
}

// Returns with one pin. Initial open is private, reopens hold file_lock_.
bool PackageFile::open_locked(std::string* error, bool* retryable) {
    auto& streams = pool();
    FileVersion version{};
    auto unavailable = [&](int reason) {
        if (retryable) *retryable = true;
        return fail(reason, error);
    };
    auto check_version = [&]() -> bool {
        errno = 0;
#ifdef AMR_TEST_SWITCHES
        const bool ok = hooks.stat_file ? hooks.stat_file(path_, version) : file_version(path_, version);
#else
        const bool ok = file_version(path_, version);
#endif
        if (!ok) {
            if (errno) return unavailable(errno);
            // sceIoGetstat may fail without setting the C library's errno.
            if (retryable) *retryable = true;
            io_error_ = "cannot open " + path_ + ": stat failed (errno=0)";
            if (error) *error = io_error_;
            errno = 0;
            return false;
        }
        if (size_ && version != version_) return fail(EIO, error);
        return version[0] || fail(EINVAL, error);
    };
#ifdef _WIN32
    // The host stat adapter opens a temporary descriptor for the volume ID.
    // Reject missing paths without a descriptor, then stat inside the budget.
    if (_access(path_.c_str(), 0) != 0 && !vfs::packed_version(path_, version))
        return unavailable(errno ? errno : ENOENT);
#else
    if (!check_version()) return false;
#endif

    std::FILE* old = nullptr;
    auto& counts = streams.counts;
    {
        std::unique_lock<std::mutex> guard(streams.lock);
        while (counts.live_open_files + streams.reserved == streams.files.size()) {
            PackageFile* victim = nullptr;
            uint64_t oldest = UINT64_MAX;
            for (auto* candidate : streams.files) {
                if (!candidate || candidate->pins_) continue;
                const auto stamp = candidate->last_use_.load(std::memory_order_relaxed);
                if (!victim || stamp < oldest) {
                    victim = candidate;
                    oldest = stamp;
                }
            }
            if (victim) {
                streams.remove(victim);
                // Last access to the victim. Its destructor may now skip the pool.
                old = victim->file_.exchange(nullptr);
                break;
            }
#ifdef AMR_TEST_SWITCHES
            if (hooks.before_wait) hooks.before_wait();
#endif
            streams.available.wait(guard);
        }
        if (!old) ++streams.reserved;
    }
    // Keep the slot charged while closing an evicted stream, checking the
    // path and constructing the VFS reader (which may throw on allocation).
    struct Reservation {
        PackageStreams& streams;
        bool active = true;
        ~Reservation() { if (active) streams.release_slot(); }
    } reservation{streams};
    if (old) std::fclose(old);
#ifdef _WIN32
    if (!check_version()) return false;
#endif
    errno = 0;
#ifdef AMR_TEST_SWITCHES
    std::FILE* f = hooks.open_file ? hooks.open_file(path_) : amr::vfs::open_stdio(path_);
#else
    std::FILE* f = amr::vfs::open_stdio(path_);
#endif
    if (!f) return unavailable(errno);
#if defined(ME_VITA)
    // August VitaSDK (64aa7aa3) defaults to 1 KiB. November (2e428297)
    // uses st_blksize (64 KiB) for loose files, still 1 KiB for funopen.
    // Let fread pass AMB window fills and section tails straight to read or funopen.
    if (path_.size() >= 4 && path_.compare(path_.size() - 4, 4, ".amb") == 0)
        std::setvbuf(f, nullptr, _IONBF, 0);
    else if (!package_body_blob_enabled(*context_))
        std::setvbuf(f, nullptr, _IOFBF, 128 * 1024);
#endif
    const long n = std::fseek(f, 0, SEEK_END) == 0 ? std::ftell(f) : -1;
    if (n <= 0 || (size_ && uint64_t(n) != size_)) {
        const int reason = n < 0 ? errno : EIO;
        std::fclose(f);
        return fail(reason, error);
    }
    if (!size_) {
        cursor_ = 0;
        size_ = uint64_t(n);
        version_ = version;
    }
    if (cursor_ != UINT64_MAX && std::fseek(f, long(cursor_), SEEK_SET) != 0)
        cursor_ = UINT64_MAX;
    std::lock_guard<std::mutex> guard(streams.lock);
    --streams.reserved;
    reservation.active = false;
    file_ = f;
    ++pins_;
    last_use_ = ++streams.clock;
    streams.files[counts.live_open_files++] = this;
    if (counts.live_open_files > counts.peak_open_files)
        counts.peak_open_files = counts.live_open_files;
    return true;
}

void PackageFile::park() {
    std::lock_guard<std::mutex> local(file_lock_);
    if (!file_) return;
    auto& streams = pool();
    std::FILE* f;
    {
        std::lock_guard<std::mutex> guard(streams.lock);
        f = file_.exchange(nullptr);
        if (!f) return;
        streams.remove(this);
    }
#ifdef AMR_TEST_SWITCHES
    if (hooks.close_file) hooks.close_file(f);
    else
#endif
        std::fclose(f);
    streams.release_slot();
}

PackageFile::~PackageFile() { park(); }

namespace {
// The readahead window. Measured on att9: the card serves 64 KiB freads at
// 3.8 MB/s and one multi-megabyte fread at 3.0 MB/s, so the read shape buys no
// throughput; what costs is every byte pulled past what the parsers ask for.
// The startup body walk asks for ~400-byte tagged prefixes from bodies that
// sit in runs spread over the file: the 64 KiB window served 41% of the bytes
// it pulled (host: 27.0 MB pulled for 12.3 MB of prefixes), a 16 KiB one 59%
// for 1.7x the reads. A jump pulls only the block the scan's first steps reach
// into instead of a 4 KiB tail. kReadGap is how far past the window a request
// may sit and still continue it, so a longer prefix turns into a window read.
// `read_window <KiB>` in run.cfg sets the window (block = window/16); 64
// reproduces the pre-CB geometry exactly.
constexpr size_t kReadGap = 4 * 1024;

// v536 maps list dense runs of small exports in file order interspersed
// with very large native payloads. Include the next tag prefix, not the
// rest of its pixels/audio. The map is only a hint: never assume ordering.
constexpr size_t kRunWindow = 64 * 1024;
size_t export_run_bytes(const ExportEntry* run, size_t count) {
    size_t bytes = 0;
    for (size_t i = 0; i < count && bytes < kRunWindow; ++i) {
        if (size_t(run[i].serial_offset) != size_t(run->serial_offset) + bytes) break;
        const size_t size = size_t(run[i].serial_size);
        if (!size) break;
        if (size > 10 * 1024) {
            bytes += 3 * 1024;
            break;
        }
        bytes += size;
    }
    return std::min(bytes, kRunWindow);
}

// The host tools have no run.cfg: AMR_READ_WINDOW=<KiB> sets the same window
// there, so a before/after pair can be measured from one build.
void set_read_window(PackageLoadContext& context, size_t window_bytes) {
    context.geometry_fixed = true;
    const size_t w = std::clamp<size_t>(window_bytes, 1024, 256 * 1024);
    context.window = w;
    context.block = std::max<size_t>(256, w / 16);
}

void init_geometry_from_env(PackageLoadContext& context) {
    if (context.geometry_fixed) return;
    context.geometry_fixed = true;
    const char* v = std::getenv("AMR_READ_WINDOW");
    if (v && *v) {
        const double kib = std::atof(v);
        if (kib >= 1.0 && kib <= 256.0) set_read_window(context, size_t(kib * 1024.0));
    }
}

size_t size_bucket(size_t n) {
    size_t b = 0;
    while (b < 7 && n > (size_t(1) << (10 + 2 * b))) ++b;
    return b;
}
}  // namespace

void package_read_window(size_t window_bytes) {
    set_read_window(owner_package_context(), window_bytes);
}
size_t package_read_window_bytes() { return owner_package_context().window; }
size_t package_read_block_bytes() { return owner_package_context().block; }

const char* const kIoHistLabels[8] = {"<=1K", "<=4K", "<=16K", "<=64K",
                                      "<=256K", "<=1M", "<=4M", ">4M"};

uint64_t package_disk_bytes() { return owner_package_context().io.disk_bytes; }
uint64_t package_disk_reads() { return owner_package_context().io.reads; }

IoCounters begin_tick_io() {
    auto& io = owner_package_context().io;
    io.max_us = 0;
    io.max_file[0] = 0;
    return io;
}

static void account_time(IoCounters& io, uint64_t us, const char* file) {
    io.read_us += us;
    if (us <= io.max_us) return;
    io.max_us = us;
    std::snprintf(io.max_file, sizeof io.max_file, "%s", file);
}

struct PackageReadTimer {
    IoCounters& io;
    const char* file;
    uint64_t start = activation_clock();
    ~PackageReadTimer() { account_time(io, activation_clock() - start, file); }
};

void package_account_read(IoCounters& io, size_t bytes, uint64_t read_us, const char* file) {
    io.disk_bytes += bytes;
    ++io.reads;
    account_time(io, read_us, file);
    ++io.hist[size_bucket(bytes)];
}
IoCounters io_counters() { return owner_package_context().io; }

IoCounters io_delta(const IoCounters& before) {
    IoCounters d = io_counters();
    d.requests -= before.requests;
    d.reads -= before.reads;
    d.seeks -= before.seeks;
    d.disk_bytes -= before.disk_bytes;
    d.served_bytes -= before.served_bytes;
    d.window_hits -= before.window_hits;
    d.jump_reads -= before.jump_reads;
    d.native_reopens -= before.native_reopens;
    d.read_us = d.read_us > before.read_us ? d.read_us - before.read_us : 0;
    for (int i = 0; i < 8; ++i) d.hist[i] -= before.hist[i];
    return d;
}

std::string io_histogram(const IoCounters& c) {
    std::string out;
    for (int i = 0; i < 8; ++i) {
        if (!c.hist[i]) continue;
        if (!out.empty()) out += ' ';
        out += kIoHistLabels[i];
        out += ':';
        out += std::to_string(c.hist[i]);
    }
    return out.empty() ? std::string("-") : out;
}

BodyIoCounters body_io_counters() { return owner_package_context().bodies; }

BodyIoCounters body_io_delta(const BodyIoCounters& before) {
    const auto& current = owner_package_context().bodies;
    BodyIoCounters d;
    d.prefix_reads = current.prefix_reads - before.prefix_reads;
    d.prefix_bytes = current.prefix_bytes - before.prefix_bytes;
    d.prefix_serial = current.prefix_serial - before.prefix_serial;
    d.whole_reads = current.whole_reads - before.whole_reads;
    d.whole_bytes = current.whole_bytes - before.whole_bytes;
    return d;
}

// Direct AMB1 section reads discard the window but leave stdio positioned
// for the next section. Keep the cursor independent of the readahead policy.
size_t PackageFile::read_disk(uint64_t offset, void* dst, size_t n) {
#ifdef AMR_TEST_SWITCHES
    if (before_disk_read) before_disk_read();
#endif
    ArrivalZone read(ArrivalPhase::Read);
    PackageReadTimer read_timer{context_->io, filename_.c_str()};
    if (offset != cursor_) {
        ++context_->io.seeks;
        if (std::fseek(file_, long(offset), SEEK_SET) != 0) {
            cursor_ = UINT64_MAX;
            return 0;
        }
    }
#ifdef AMR_TEST_SWITCHES
    const size_t got = hooks.read_file ? hooks.read_file(dst, n, file_, path_) :
                                         std::fread(dst, 1, n, file_);
#else
    const size_t got = std::fread(dst, 1, n, file_);
#endif
    cursor_ = got == n ? offset + got : UINT64_MAX;
    arrival_read(got);
    disk_ += uint64_t(got);
    context_->io.reads += 1;
    context_->io.disk_bytes += uint64_t(got);
    ++context_->io.hist[size_bucket(n)];
    return got;
}

bool PackageFile::read(uint64_t offset, void* dst, size_t n) {
    return read(offset, dst, n, nullptr, 0);
}

bool PackageFile::read(uint64_t offset, void* dst, size_t n, const ExportEntry* run, size_t count,
                       bool* retryable) {
    if (retryable) *retryable = false;
    if (n == 0) return true;
    std::lock_guard<std::mutex> local(file_lock_);
    io_error_.clear();
    std::optional<perf::Zone> zone;
    if (context_->profile) zone.emplace(perf::kIo);
    ++context_->io.requests;
    if (offset > size_ || n > size_ - offset) return false;
    auto& streams = pool();
    if (n <= window_len_ && offset >= window_off_ && offset + n <= window_off_ + window_len_) {
        last_use_ = ++streams.clock;
        std::memcpy(dst, window_.data() + size_t(offset - window_off_), n);
        read_ += n;
        context_->io.served_bytes += n;
        ++context_->io.window_hits;
        return true;
    }
    {
        std::lock_guard<std::mutex> guard(streams.lock);
        if (file_) {
            ++pins_;
            last_use_ = ++streams.clock;
        }
    }
    if (!file_ && !open_locked(nullptr, retryable)) return false;
    Pin pin{*this};
    // On a miss starting inside the window, its remaining bytes are a
    // strict prefix of the request. Both paths can continue at the cursor.
    const uint64_t end = window_off_ + window_len_;
    const size_t prefix = offset >= window_off_ && offset < end ? size_t(end - offset) : 0;
    if (n > context_->window) {
        if (prefix) std::memcpy(dst, window_.data() + size_t(offset - window_off_), prefix);
        window_len_ = 0;
        const size_t got = read_disk(offset + prefix, static_cast<uint8_t*>(dst) + prefix, n - prefix);
        read_ += uint64_t(prefix + got);
        context_->io.served_bytes += uint64_t(prefix + got);
        return prefix + got == n;
    }
    // A forward read continues a body: pull a whole window, the next 256-byte
    // step is free. A jump (another package or another export area) reads one
    // card block, so a scattered access pattern does not pay a window each time.
    const bool forward =
        offset >= window_off_ && offset <= window_off_ + window_len_ + kReadGap;
    if (!forward) ++context_->io.jump_reads;
    // At least the caller's n, which can be up to the window after a jump.
    // During startup the native exports are visited in serial order. Fill
    // the existing bounded window even at the head of a new run.
    size_t ahead = (forward || animation_retention) ? context_->window : context_->block;
    if (!offset && n == kSummaryBytes) ahead = n;
    if (run && offset >= window_off_) {
        // Pull a run only at its first byte. A longer tag list extends in
        // short steps, and a backwards archetype lookup stays a jump.
        ahead = offset == uint64_t(run->serial_offset) ? export_run_bytes(run, count) : 4096;
    }
    const size_t pull = std::max(ahead, n);
    const size_t want = size_t(std::min<uint64_t>(pull, size_ - offset));
    if (window_.size() < want)
        window_.resize(want > context_->window ? kRunWindow : context_->window);
    if (prefix) std::memmove(window_.data(), window_.data() + size_t(offset - window_off_), prefix);
    window_len_ = 0;
    if (read_disk(offset + prefix, window_.data() + prefix, want - prefix) != want - prefix)
        return false;
    window_off_ = offset;
    window_len_ = want;
    std::memcpy(dst, window_.data(), n);
    read_ += n;
    context_->io.served_bytes += n;
    return true;
}

std::unique_ptr<Package> Package::load(const std::string& name, std::vector<uint8_t> bytes,
                                       std::string* error) {
    std::string dummy;
    std::string* err = error ? error : &dummy;
    auto p = std::unique_ptr<Package>(new Package(owner_package_context()));
    p->name_ = name;
    p->fname_ = p->name_table().make(name);
    p->mode_ = Mode::kWhole;
    p->bytes_ = std::move(bytes);
    p->file_size_ = p->bytes_.size();
    Reader r(p->bytes_.data(), p->bytes_.size(), true);
    if (!parse_summary(r, p->summary_, err)) return nullptr;
    const int32_t limit = int32_t(p->bytes_.size());
    if (p->parse_maps(r, 0, limit, err) != MapStatus::kOk) return nullptr;
    return p;
}

// Summary, then the name, import and export maps. `r` covers the file from
// `base` and the offsets in the summary are absolute, so both loaders share
// this code: the whole-image one passes base 0 and the file itself, the
// streaming one passes the table window.
Package::MapStatus Package::parse_maps(Reader& r, uint64_t base, int32_t limit,
                                       std::string* err, const uint8_t* columns) {
    PackageSummary& s = summary_;
    if (s.name_count < 0 || s.import_count < 0 || s.export_count < 0 || s.name_offset < 0 ||
        s.import_offset < 0 || s.export_offset < 0 || s.name_offset > limit ||
        s.import_offset > limit || s.export_offset > limit ||
        s.name_count > (limit - s.name_offset) / 12 ||
        s.import_count > (limit - s.import_offset) / 28 ||
        s.export_count > (limit - s.export_offset) / (s.is_me() ? 72 : 68)) {
        *err = "bad table counts/offsets";
        return MapStatus::kInvalid;
    }
    auto seek_table = [&](int32_t off) {
        if (uint64_t(off) < base) { r.fail(); return; }
        r.seek(size_t(uint64_t(off) - base));
    };
    names_.clear();
    imports_.clear();
    exports_.clear();

    seek_table(s.name_offset);
    names_.reserve(size_t(s.name_count));
    auto& table = name_table();
    if (table.in_block()) {
        // The text is at most what the map takes in the file.
        Reader ahead = r;
        const size_t from = ahead.pos();
        for (int32_t i = 0; i < s.name_count && ahead.ok(); ++i) {
            const int64_t n = ahead.i32();
            ahead.skip(size_t(n < 0 ? -n * 2 : n) + 8);
        }
        if (ahead.ok()) table.reserve(size_t(s.name_count), ahead.pos() - from - size_t(s.name_count) * 12);
        std::string wide;
        for (int32_t i = 0; i < s.name_count; ++i) {
            const std::string_view t = r.fstring_view(wide);
            r.skip(8);  // name flags
            if (!r.ok()) break;
            names_.push_back(Name{table.intern(t, wide), 0});
        }
    } else for (int32_t i = 0; i < s.name_count; ++i) {
        std::string t = r.fstring();
        r.skip(8);  // name flags
        if (!r.ok()) break;
        names_.push_back(Name{table.intern(t), 0});
    }
    if (!r.ok()) { *err = "truncated name map"; return MapStatus::kTruncated; }

    seek_table(s.import_offset);
    imports_.resize(size_t(s.import_count));
    for (auto& im : imports_) {
        im.class_package = read_name(r);
        im.class_name = read_name(r);
        im.outer = r.i32();
        im.name = read_name(r);
    }
    if (!r.ok()) { *err = "truncated import map"; return MapStatus::kTruncated; }

    seek_table(s.export_offset);
    exports_.resize(size_t(s.export_count));
    if (columns) {
        if (!wsn::restore(columns, names_, exports_, limit)) {
            *err = "invalid WSN1 exports";
            return MapStatus::kInvalid;
        }
    } else for (auto& ex : exports_) {
        ex.class_index = r.i32();
        ex.super_index = r.i32();
        ex.outer = r.i32();
        ex.name = read_name(r);
        ex.archetype = r.i32();
        ex.object_flags = r.u64();
        ex.serial_size = r.i32();
        ex.serial_offset = r.i32();
        if (s.is_me()) {
            const int32_t components = r.i32();
            if (components < 0 || size_t(components) > r.remaining() / 12) { r.fail(); break; }
            r.skip(size_t(components) * 12);  // FName and component index
        }
        ex.export_flags = r.u32();
        int32_t net = r.i32();  // generation net object counts
        if (net < 0 || net > 4096) { r.fail(); break; }
        r.skip(size_t(net) * 4);
        r.skip(16);  // package guid (forced exports)
        r.skip(4);   // package flags (forced exports)
        if (!r.ok() || ex.serial_size < 0 || ex.serial_offset < 0 ||
            int64_t(ex.serial_offset) + ex.serial_size > limit) {
            r.fail();
            break;
        }
    }
    if (!r.ok()) { *err = "truncated or invalid export map"; return MapStatus::kTruncated; }
    if (!columns && s.is_me() && base + r.pos() != uint64_t(s.depends_offset)) {
        *err = "v536 export table does not end at the depends map";
        return MapStatus::kInvalid;
    }
    auto bad = [&](int32_t i) { return i > s.export_count || i < -s.import_count; };
    for (const auto& im : imports_) {
        if (bad(im.outer)) {
            *err = "import outer out of range";
            return MapStatus::kInvalid;
        }
    }
    for (const auto& ex : exports_) {
        if (bad(ex.class_index) || bad(ex.super_index) || bad(ex.outer) || bad(ex.archetype)) {
            *err = "export references an index out of range";
            return MapStatus::kInvalid;
        }
    }
    return MapStatus::kOk;
}

Package::Mode Package::default_mode() {
    static const Mode mode = [] {
        const char* v = std::getenv("AMR_PACKAGE_MODE");
        if (v && (v[0] == 'w' || v[0] == 'W')) return Mode::kWhole;
        return Mode::kStream;
    }();
    return mode;
}

const char* Package::mode_name(Mode m) {
    return m == Mode::kWhole ? "whole" : "stream";
}

std::unique_ptr<Package> Package::load_file(const std::string& path, std::string* error) {
    return load_file(path, default_mode(), error);
}

static std::string package_basename(const std::string& path) {
    std::string base = path;
    size_t slash = base.find_last_of("/\\:");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    size_t dot = base.find('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    return base;
}

std::unique_ptr<Package> Package::load_stream(const std::string& path, std::string* error,
                                               PackageLoadContext& context) {
    std::string dummy;
    return open_stream(package_basename(path), path, error ? error : &dummy, context);
}

std::unique_ptr<Package> Package::load_file(const std::string& path, Mode mode,
                                            std::string* error) {
    if (mode == Mode::kStream) return load_stream(path, error, owner_package_context());
    std::string dummy;
    std::string* err = error ? error : &dummy;
    const std::string base = package_basename(path);
    if(bundle_config().enabled)bundle_note("BUNDLE FALLBACK package "+base+": explicit whole mode; RAW PACKAGE PATH");

    auto f = PackageFile::open(path, err);
    if (!f) return nullptr;
    std::vector<uint8_t> bytes(size_t(f->size()));
    if (!bytes.empty() && !f->read(0, bytes.data(), bytes.size())) {
        *err = "short read " + path;
        return nullptr;
    }
    auto p = load(base, std::move(bytes), err);
    if (p) {
        p->source_path_ = path;
        p->source_version_ = f->version();
    }
    return p;
}

// The name, import and export tables are laid out in one run; its end is the
// next section above the last table (the depends table in the game's files).
// The AMB1 cook writes these bytes as section 0, so the blob and the file path
// feed parse_maps the same window.
void Package::table_region(uint64_t file_size, const PackageSummary& s, uint64_t* base,
                           uint64_t* end) {
    const int32_t min_off = std::min({s.name_offset, s.import_offset, s.export_offset});
    const int32_t max_off = std::max({s.name_offset, s.import_offset, s.export_offset});
    *base = uint64_t(std::max(min_off, 0));
    uint64_t stop = file_size;
    for (int32_t o : {s.name_offset, s.import_offset, s.export_offset, s.depends_offset})
        if (o > max_off && uint64_t(o) < stop) stop = uint64_t(o);
    if (stop <= *base) stop = file_size;
    *end = stop;
}

// Streams the summary and the three tables, leaving the export bodies on disk.
std::unique_ptr<Package> Package::open_stream(const std::string& name, const std::string& path,
                                              std::string* err, PackageLoadContext& context) {
    if (!context.bundles.enabled) return open_stream_raw(name, path, err, context);
    auto file = PackageFile::open(path, err, context);
    if (!file) return nullptr;
    auto p = std::unique_ptr<Package>(new Package(context));
    p->name_ = name;
    p->source_path_ = path;
    p->fname_ = context.names.make(name);
    p->mode_ = Mode::kStream;
    p->file_size_ = file->size();
    p->source_version_ = file->version();
    p->file_ = std::move(file);

    std::string why;
    if (p->load_activation(&why)) return p;
    bundle_note("BUNDLE FALLBACK package " + name + ": " + why + "; RAW PACKAGE PATH");
    // Failed bundle parsing must not leave partially initialized maps/arenas.
    return open_stream_raw(name, path, err, context);
}

// Unlike ScenarioHost, the PC runtime has no global deployment stamp. Use
// only an explicitly staged sibling stamp, never a previous directory's ID.
static std::unique_ptr<BodyBlob> open_body_blob(const Package& p, PackageLoadContext& context) {
    if (!package_body_blob_enabled(context)) return nullptr;
    const auto& path = p.source_path();
    auto open = [&] {
        std::string why;
        return BodyBlob::open(p, body_blob_path(path), &why, context);
    };
    if (!context.pack_id.empty() && !p.summary().is_me()) return open();
    if (!p.summary().is_me()) return nullptr;
    ArrivalZone stamp(ArrivalPhase::Read);
    const auto start = activation_clock();
    auto id = read_pack_stamp(path.substr(0, path.find_last_of("/\\:") + 1) + "me-boot.id");
    if (id.empty()) return nullptr;
    package_account_read(context.io, id.size() + 1, activation_clock() - start, "me-boot.id");
    if (!context.pack_id.empty()) return context.pack_id == id ? open() : nullptr;
    // The context belongs to one worker. BodyBlob only needs the ID while
    // checking its header; don't change the caller's configuration.
    struct Restore {
        std::string& id;
        ~Restore() { id.clear(); }
    } restore{context.pack_id};
    context.pack_id = std::move(id);
    return open();
}

std::unique_ptr<Package> Package::open_stream_raw(const std::string& name, const std::string& path,
                                                  std::string* err, PackageLoadContext& context) {
    auto file = PackageFile::open(path, err, context);
    if (!file) return nullptr;
    auto p = std::unique_ptr<Package>(new Package(context));
    p->name_ = name;
    p->source_path_ = path;
    p->fname_ = context.names.make(name);
    p->mode_ = Mode::kStream;
    p->file_size_ = file->size();
    p->source_version_ = file->version();
    p->file_ = std::move(file);
    uint64_t head = std::min<uint64_t>(p->file_size_, kSummaryBytes);
    std::vector<uint8_t> buf;
    for (;;) {
        buf.resize(size_t(head));
        if (!p->file_->read(0, buf.data(), buf.size())) {
            *err = "short read " + path;
            return nullptr;
        }
        p->table_bytes_ += head;
        Reader r(buf.data(), buf.size(), true);
        std::string why;
        if (parse_summary(r, p->summary_, &why)) break;
        if (why != "truncated summary" || head >= p->file_size_) {
            *err = why;
            return nullptr;
        }
        head = std::min<uint64_t>(p->file_size_, head * 2);
    }

    uint64_t base = 0, end = 0;
    table_region(p->file_size_, p->summary_, &base, &end);

    // AMB1: the cooked tables and bodies, when this package has a blob that
    // passes the identity check. The tables come from section 0, so the table
    // read below does not happen; the parsers see the same bytes as before.
    if (auto blob = open_body_blob(*p, context)) {
        std::string why;
        size_t table = 0;
        const uint8_t* tab = blob->tables(&table);
        if (tab && table > 0) {
            const uint8_t* columns = nullptr;
            const auto* prefix = tab;
            if (blob->snapshot()) {
                // BodyBlob::open checked the complete span before any name is interned.
                const size_t count = size_t(p->summary_.export_count);
                columns = tab + sizeof(wsn::Header) + count * sizeof(wsn::PathKey);
                prefix = columns + count * sizeof(wsn::Export);
            }
            Reader r(prefix, table - size_t(prefix - tab), p->summary_.big_endian());
            const MapStatus st = p->parse_maps(r, base, int32_t(p->file_size_), &why, columns);
            if (st == MapStatus::kOk && blob->bind(p->exports_, &why)) {
                p->table_bytes_ += uint64_t(table);
                blob->release_tables();
                p->blob_ = std::move(blob);
            }
        }
        // A rejected blob is logged once by the load phase line (the counters
        // carry the reason); the loader then takes today's path, so a stale or
        // damaged file costs nothing but its header read.
    }

    if (!p->blob_) {
        uint64_t want = end > base ? end - base : 0;
        if (want == 0) want = std::min<uint64_t>(p->file_size_, 4096);
        for (;;) {
            buf.resize(size_t(want));
            if (!p->file_->read(base, buf.data(), buf.size())) {
                *err = "short read " + path;
                return nullptr;
            }
            p->table_bytes_ += want;
            Reader r(buf.data(), buf.size(), p->summary_.big_endian());
            std::string why;
            const MapStatus st = p->parse_maps(r, base, int32_t(p->file_size_), &why);
            if (st == MapStatus::kOk) break;
            if (st == MapStatus::kInvalid || base + want >= p->file_size_) {
                *err = why;
                return nullptr;
            }
            want = std::min<uint64_t>(p->file_size_ - base, want * 2);
        }
    }
    p->reads_.assign(p->exports_.size(), 0);
    p->bodies_.assign(p->exports_.size(), BodyRef{});
    return p;
}

// The same loader policy cooks every export, including template-layout probes
// and whole-body fallback; traces are a coverage check, never a cooking input.
bool Package::cook_activation(std::vector<uint8_t>* raw,std::string* error) const {
    auto put=[&](uint32_t n){for(int i=0;i<4;++i)raw->push_back(uint8_t(n>>(8*i)));};
    uint64_t head=std::min<uint64_t>(file_size_,kSummaryBytes);std::vector<uint8_t> summary;
    for(;;){summary.resize(size_t(head));if(!read_range(0,summary.data(),summary.size()))return false;
        Reader r(summary.data(),summary.size(),true);PackageSummary ss;std::string why;
        if(parse_summary(r,ss,&why))break;
        if(why!="truncated summary"||head>=file_size_){if(error)*error=why;return false;}head=std::min(file_size_,head*2);}
    uint64_t base=0,end=0;table_region(file_size_,summary_,&base,&end);
    if(end<=base||end-base>16*1024*1024)return false;
    std::vector<uint8_t> tables(size_t(end-base));if(!read_range(base,tables.data(),tables.size()))return false;
    raw->clear();put(uint32_t(summary.size()));put(uint32_t(base));put(uint32_t(tables.size()));put(uint32_t(exports_.size()));
    raw->resize(16+exports_.size()*4);
    raw->insert(raw->end(),summary.begin(),summary.end());raw->insert(raw->end(),tables.begin(),tables.end());
    std::vector<uint8_t> body;
    for(size_t e=0;e<exports_.size();++e){bool whole;
        if(!cooked_body(e,&body,&whole))return false;
        for(int i=0;i<4;++i)(*raw)[16+e*4+i]=uint8_t(body.size()>>(8*i));
        raw->insert(raw->end(),body.begin(),body.end());
    }
    return true;
}
bool Package::load_activation(std::string* error) {
    BundleImage image;if(!bundle_load('p', name_, file_size_, &image, error, context_->bundles, context_->io))return false;
    auto fail=[&](const char* why){if(error)*error=why;return false;};
    if (image.size < 16) return fail("package index");
    const auto* b = image.data.get();
    uint32_t ns=bundle_word(b),base=bundle_word(b+4),nt=bundle_word(b+8),ne=bundle_word(b+12);
    size_t at=16+uint64_t(ne)*4;
    if(ne>1000000||uint64_t(at)+ns+nt>image.size)return fail("package range lengths");
    Reader summary(b+at,ns,true);if(!parse_summary(summary,summary_,error))return false;at+=ns;
    uint64_t expected_base=0,end=0;table_region(file_size_,summary_,&expected_base,&end);
    if(base!=expected_base||nt!=end-expected_base)return fail("package table range");
    Reader tables(b+at,nt,summary_.big_endian());if(parse_maps(tables,base,int32_t(file_size_),error)!=MapStatus::kOk||exports_.size()!=ne)return false;at+=nt;
    bodies_.resize(ne);reads_.assign(ne,0);
    for(size_t e=0;e<ne;++e){uint32_t n=bundle_word(b+16+e*4);
        if(n>uint32_t(std::max(0,exports_[e].serial_size))||n>image.size-at)return fail("package body range");
        bodies_[e]={b+at,n};at+=n;
    }
    if(at!=image.size)return fail("package trailing bytes");
    table_bytes_=ns+nt;activation_bundle_=true;
    body_block_bytes_.push_back(uint32_t(image.capacity));body_blocks_.push_back(std::move(image.data));
    // This dedicated block is full. Any subsequent lazy body gets a fresh arena.
    body_block_used_=body_block_bytes_.back();
    return true;
}

// Field bodies (class, function, state, struct, enum, const, property) are
// parsed from the first byte to the last: the linker's parse_field reads the
// whole body and requires that nothing is left. Everything else is an
// instance: a tagged property list followed by cooked native data.
bool Package::export_is_field(size_t e) const {
    const int32_t index = exports_[e].class_index;
    if (!index) return true;
    const Name name = index_name(index);
    if (name.number) return false;  // No numbered spelling is a field meta-class.
    const std::string_view c = name_table().view(name.index);
    static const char* const kField[] = {
        "Class", "Function", "State", "ScriptStruct", "Struct", "Enum", "Const", "Package",
        "Field", "Property", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty",
        "ObjectProperty", "ClassProperty", "ComponentProperty", "NameProperty", "StrProperty",
        "StructProperty", "ArrayProperty", "MapProperty", "DelegateProperty",
        "InterfaceProperty",
    };
    for (const char* k : kField)
        if (c == k) return true;
    return false;
}

bool Package::read_export_bytes(size_t e, size_t offset, void* dst, size_t n) const {
    const auto& ex = exports_[e];
    const bool scan = summary_.is_me() && !bodies_released_;
    return file_->read(uint64_t(ex.serial_offset) + offset, dst, n,
                       scan ? &ex : nullptr, exports_.size() - e);
}

// The prefix of an instance body: [state frame][NetIndex][tagged list]. The
// scan walks tag headers only (name, type, size, array index, the struct or
// enum name a struct/byte tag carries) and steps over each value by its Size,
// so the native data after the list is never read. It mirrors the header read
// and the 4/8/12/16-byte template-record candidates of Instancer::parse_body.
bool Package::read_instance_prefix(size_t e, std::vector<uint8_t>* bytes) const {
    const ExportEntry& ex = exports_[e];
    const uint64_t size = uint64_t(ex.serial_size > 0 ? ex.serial_size : 0);
    if (size == 0) return false;
    bytes->clear();

    auto ensure = [&](uint64_t end) {
        if (end > size) return false;
        if (end <= bytes->size()) return true;
        // Append in small fixed steps: the read-ahead bandwidth is the startup
        // cost on the console, so a body is never fetched further than a step
        // past the part its tag list needs.
        const uint64_t step = 256;
        const uint64_t grow = std::min<uint64_t>(size, std::max(end, bytes->size() + step));
        const size_t old = bytes->size();
        bytes->resize(size_t(grow));
        if (!read_export_bytes(e, old, bytes->data() + old, size_t(grow - old))) {
            io_error_ = file_ && !file_->io_error().empty() ? file_->io_error() :
                        "short read of " + name_ + " export " + std::to_string(e);
            return false;
        }
        return true;
    };
    auto u32_at = [&](uint64_t off, uint32_t* v) {
        if (!ensure(off + 4)) return false;
        const uint8_t* b = bytes->data() + off;
        *v = Reader(b, 4, summary_.big_endian()).u32();
        return true;
    };
    auto i32_at = [&](uint64_t off, int32_t* v) {
        uint32_t u = 0;
        if (!u32_at(off, &u)) return false;
        *v = int32_t(u);
        return true;
    };

    // Body header, as Instancer::parse_body reads it.
    uint64_t after = 0;
    if (summary_.has_state_frame(ex.object_flags)) {
        int32_t node = 0, stack = 0;
        const size_t stack_at = 16 + summary_.latent_bytes();
        if (!i32_at(0, &node) || !i32_at(stack_at, &stack)) return false;
        if (stack < 0 || stack > 4096) return false;
        after = stack_at + 4 + uint64_t(stack) * 12;
        if (node != 0) after += 4;
    }
    after += 4;  // NetIndex
    if (!ensure(after)) return false;

    auto& table = name_table();
    const Name struct_name = table.make("StructProperty");
    const Name bool_name = table.make("BoolProperty");
    const Name byte_name = table.make("ByteProperty");
    auto same = [&](uint32_t idx, uint32_t num, const Name& want) {
        return idx < names_.size() && Name{names_[size_t(idx)].index, int32_t(num)} == want;
    };
    // The tag types a real tagged list can carry. A template record misread as
    // a tag has an arbitrary name here, which is how the scan rejects it.
    static const char* const kTagTypes[] = {
        "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "ObjectProperty",
        "ClassProperty", "ComponentProperty", "NameProperty", "StrProperty", "StructProperty",
        "ArrayProperty", "MapProperty", "DelegateProperty", "InterfaceProperty"};
    // Every name this package can reference was interned by parse_maps.
    // Names added later cannot turn a miss into a local tag type.
    if (!tag_types_) {
        auto& ids = tag_types_.emplace();
        static_assert(std::size(kTagTypes) == TagTypeIds{}.size());
        for (size_t i = 0; i < ids.size(); ++i) ids[i] = table.find(kTagTypes[i]);
    }
    auto known_type = [&](uint32_t idx, uint32_t num) {
        if (num != 0 || idx >= names_.size()) return false;
        const uint32_t g = names_[size_t(idx)].index;
        for (uint32_t id : *tag_types_)
            if (id == g) return true;
        return false;
    };
    struct Walk {
        uint64_t end = 0;   // bytes walked: the list end or where the walk stopped
        bool terminated = false;  // ended on the None name
        bool typed = true;        // every tag had a known property type
    };
    // Walks one candidate tag list. `end` is how far the walk reached even when
    // it did not find the terminating None: a failed attempt in the instancer
    // reads that far, so the body must hold it. The reach counts the tag header
    // fields the parser would have read successfully. `read` supplies one
    // package-order word; the plain layout reads through the prefix buffer, the
    // template-record probes through a small window that is thrown away.
    auto walk = [&](uint64_t start, auto&& read) {
        Walk w;
        uint64_t p = start;
        uint64_t reach = start;
        for (int guard = 0; guard < kTagScanLimit; ++guard) {
            // read_name() consumes both words before it checks the index, so a
            // bad index still leaves the parser 8 bytes further in.
            uint32_t name_idx = 0, name_num = 0;
            if (!read(p, &name_idx)) break;
            reach = std::max(reach, p + 4);
            if (!read(p + 4, &name_num)) break;
            reach = std::max(reach, p + 8);
            if (name_idx >= names_.size()) break;
            const Name tag{names_[size_t(name_idx)].index, int32_t(name_num)};
            if (tag.none()) {
                w.end = p + 8;
                w.terminated = true;
                return w;
            }
            uint32_t type_idx = 0, type_num = 0, size_bits = 0, array_bits = 0;
            if (!read(p + 8, &type_idx)) break;
            reach = std::max(reach, p + 12);
            if (!read(p + 12, &type_num)) break;
            reach = std::max(reach, p + 16);
            if (type_idx >= names_.size()) break;
            if (!read(p + 16, &size_bits)) break;
            reach = std::max(reach, p + 20);
            if (!read(p + 20, &array_bits)) break;
            (void)array_bits;
            reach = std::max(reach, p + 24);
            if (!known_type(type_idx, type_num)) w.typed = false;
            const int32_t vsize = int32_t(size_bits);
            uint64_t vstart = p + 24;
            // The parser reads the struct or enum type name, or the bool value.
            uint64_t extra = 0;
            if (same(type_idx, type_num, struct_name)) extra = 8;
            else if (same(type_idx, type_num, bool_name)) extra = summary_.bool_tag_bytes();
            else if (!summary_.is_me() && same(type_idx, type_num, byte_name)) extra = 8;
            if (extra > 0) {
                if (vstart + extra > size) break;
                vstart += extra;
                reach = std::max(reach, vstart);
            }
            if (vsize < 0 || uint64_t(vsize) > size - vstart) break;
            p = vstart + uint64_t(vsize);
            reach = p;
        }
        w.end = reach;
        return w;
    };
    // Probe window: a wrong layout can walk into the cooked native data, and
    // those bytes must not be pulled into the body prefix.
    uint8_t win[512];
    size_t win_size = 0;
    uint64_t win_off = 0;
    auto u32_win = [&](uint64_t off, uint32_t* v) {
        if (!win_size || off < win_off || off + 4 > win_off + win_size) {
            if (off + 4 > size) return false;
            win_size = size_t(std::min<uint64_t>(sizeof win, size - off));
            win_off = off;
            if (!read_export_bytes(e, size_t(off), win, win_size)) {
                win_size = 0;
                return false;
            }
        }
        const uint8_t* b = win + (off - win_off);
        *v = Reader(b, 4, summary_.big_endian()).u32();
        return true;
    };

    // The plain layout is always tried first, so its walk always counts. The
    // instancer tries the 4/8/12/16-byte template-record offsets only for an
    // export whose outer is another export, and only accepts a list that opens
    // on a property of the class and parses cleanly; such a list carries only
    // property names and known property types, so a probe that ends on None with
    // every type a property kind covers it.
    // The floor covers the opens_on_property name probes (after+16+8) and the
    // header of a failed probe at the deepest offset.
    uint64_t prefix = std::min<uint64_t>(size, after + 40);
    const Walk plain = walk(after, u32_at);
    if (plain.end > prefix) prefix = plain.end;
    if (ex.outer > 0 && !(plain.terminated && plain.typed)) {
        for (uint64_t off : {uint64_t(4), uint64_t(8), uint64_t(12), uint64_t(16)}) {
            if (after + off + 8 > size) break;
            const Walk w = walk(after + off, u32_win);
            if (w.terminated && w.typed && w.end > prefix) prefix = w.end;
        }
    }
    if (prefix <= after) return false;  // no tag list at all
    if (!ensure(prefix)) return false;
    bytes->resize(size_t(prefix));
    return true;
}

// Cook support: the bytes body() serves for export e. A field body is read
// whole (the linker parses it to its end); an instance body is the prefix the
// loader's own scan finds, or the whole body when that scan does not walk. The
// cook runs this exact decision, so the blob's entries and the file path always
// agree about which of the two a reader gets.
bool Package::cooked_body(size_t e, std::vector<uint8_t>* bytes, bool* whole) const {
    if (!bytes) return false;
    bytes->clear();
    if (whole) *whole = true;
    if (e >= exports_.size()) return false;
    const ExportEntry& ex = exports_[e];
    const size_t want = size_t(ex.serial_size > 0 ? ex.serial_size : 0);
    if (mode_ == Mode::kStream) {
        if (want > 0 && !export_is_field(e) && read_instance_prefix(e, bytes)) {
            if (whole) *whole = false;
            return true;
        }
        bytes->resize(want);
        if (want > 0 && (!file_ || !read_export_bytes(e, 0, bytes->data(), want))) {
            io_error_ = file_ && !file_->io_error().empty() ? file_->io_error() :
                        "short read of " + name_ + " export " + std::to_string(e);
            bytes->clear();
            return false;
        }
        return true;
    }
    if (int64_t(ex.serial_offset) + ex.serial_size > int64_t(bytes_.size())) return false;
    bytes->assign(bytes_.begin() + ex.serial_offset, bytes_.begin() + ex.serial_offset + ex.serial_size);
    return true;
}

const Package::BodyRef& Package::body(size_t e) const {
    static const BodyRef kNone;
    static const uint8_t kEmpty = 0;
    if (e >= bodies_.size()) return kNone;
    BodyRef& ref = bodies_[e];
    // A released body's ref points into the one shared scratch buffer, so it is
    // not a cache: every call re-reads what this reader needs.
    if (ref.data && !bodies_released_) return ref;
    const ExportEntry& ex = exports_[e];
    if (mode_ == Mode::kWhole) {
        // Only reachable through export_reader, which handles the image.
        return ref;
    }
    // AMB1: the cook ran the same field/prefix decision body() makes below and
    // stored exactly the bytes this reader would have fetched. They live in the
    // package's decoded section, so the ref points straight at them: no copy,
    // no per-export arena. After release_bodies() the sections are gone and the
    // file path serves the collision build as it did before.
    if (blob_ && !bodies_released_) {
        const uint8_t* data = nullptr;
        uint32_t bytes = 0;
        if (blob_->body(e, &data, &bytes)) {
            ref.size = bytes;
            ref.data = bytes ? data : &kEmpty;
            if (blob_->section_of(e) == 2) {
                ++context_->bodies.prefix_reads;
                context_->bodies.prefix_bytes += bytes;
                context_->bodies.prefix_serial += uint64_t(ex.serial_size > 0 ? ex.serial_size : 0);
            } else {
                ++context_->bodies.whole_reads;
                context_->bodies.whole_bytes += bytes;
            }
            return ref;
        }
    }
    if (!file_) {
        io_error_ = "read after release: " + name_ + " export " + std::to_string(e);
        return ref;
    }
    if (bodies_kept_) {
        ++late_bodies_;
        if (late_body) late_body(*this, e);
    }
    scratch_.clear();
    const size_t want = size_t(ex.serial_size > 0 ? ex.serial_size : 0);
    const uint64_t before = bodies_released_ ? file_->bytes_read() : 0;
    const bool whole = export_is_field(e) || !read_instance_prefix(e, &scratch_);
    if (whole) {
        // Whole body: a field (the linker parses all of it) or an instance
        // whose tag list the scan could not walk.
        scratch_.resize(want);
        if (want > 0 && !read_export_bytes(e, 0, scratch_.data(), want)) {
            io_error_ = file_ && !file_->io_error().empty() ? file_->io_error() :
                        "short read of " + name_ + " export " + std::to_string(e);
            scratch_.clear();
        }
    }
    if (whole) {
        ++context_->bodies.whole_reads;
        context_->bodies.whole_bytes += scratch_.size();
    } else {
        ++context_->bodies.prefix_reads;
        context_->bodies.prefix_bytes += scratch_.size();
        context_->bodies.prefix_serial += want;
    }
    if (bodies_released_ && e < reread_known_.size()) {
        if (reread_known_[e]) {
            // Already counted once: the release dropped the cache, the file read
            // is a repeat, not a new byte of the run.
            reread_bytes_ += file_->bytes_read() - before;
        } else {
            // The first post-release read of this export is the read the old
            // cached path would have done; count it and discount any repeat.
            reread_known_[e] = 1;
        }
    }
    static const uint8_t kEmptyLocal = 0;
    ref.size = uint32_t(scratch_.size());
    if (bodies_released_) {
        // No per-export arena any more: the one scratch buffer is the body.
        ref.data = scratch_.empty() ? &kEmptyLocal : scratch_.data();
        return ref;
    }
    ref.data = scratch_.empty() ? &kEmptyLocal : arena_store(scratch_.data(), scratch_.size());
    return ref;
}

const uint8_t* Package::arena_store(const uint8_t* src, size_t n) const {
    // Smaller v536 blocks bound the per-package unused tail as the window grows.
    const size_t kBlock = summary_.is_me() ? kRunWindow : 256 * 1024;
    if (n > kBlock) {
        // A body larger than a block gets its own allocation.
        std::unique_ptr<uint8_t[]> big(new uint8_t[n]);
        std::memcpy(big.get(), src, n);
        const uint8_t* out = big.get();
        body_blocks_.push_back(std::move(big));
        body_block_bytes_.push_back(uint32_t(n));
        // A dedicated large block is already occupied. The next small body
        // must not use the previous small block cursor to overwrite it.
        body_block_used_ = kBlock;
        return out;
    }
    if (body_blocks_.empty() || body_block_used_ + n > kBlock) {
        body_blocks_.push_back(std::unique_ptr<uint8_t[]>(new uint8_t[kBlock]));
        body_block_bytes_.push_back(uint32_t(kBlock));
        body_block_used_ = 0;
    }
    uint8_t* block = body_blocks_.back().get();
    std::memcpy(block + body_block_used_, src, n);
    const uint8_t* out = block + body_block_used_;
    body_block_used_ += n;
    return out;
}

Reader Package::export_reader(size_t i) const {
    if (i >= exports_.size()) return Reader();
    if (reads_.empty()) reads_.assign(exports_.size(), 0);
    if (reads_[i] != 0xFF) ++reads_[i];
    if (context_->read_stats && traces_.empty()) traces_.assign(exports_.size(), ReaderTrace{});
    ReaderTrace* trace = traces_.empty() ? nullptr : &traces_[i];
    const ExportEntry& e = exports_[i];
    Reader r;
    if (mode_ == Mode::kWhole) {
        if (int64_t(e.serial_offset) + e.serial_size <= int64_t(bytes_.size()))
            r = Reader(bytes_.data() + e.serial_offset, size_t(e.serial_size), summary_.big_endian());
    } else {
        const BodyRef& b = body(i);
        r = Reader(b.data, size_t(e.serial_size > 0 ? e.serial_size : 0), summary_.big_endian());
        r.set_loaded(b.size);
    }
    if (trace) r.trace(trace);
    return r;
}

void Package::set_read_stats(bool on) { owner_package_context().read_stats = on; }
bool Package::read_stats() { return owner_package_context().read_stats; }

size_t Package::export_read_count(size_t i) const {
    return i < reads_.size() ? size_t(reads_[i]) : 0;
}

size_t Package::exports_read() const {
    size_t n = 0;
    for (uint8_t c : reads_)
        if (c) ++n;
    return n;
}

uint64_t Package::export_bytes_read() const {
    uint64_t n = 0;
    const size_t k = std::min(reads_.size(), exports_.size());
    for (size_t i = 0; i < k; ++i)
        if (reads_[i]) n += uint64_t(exports_[i].serial_size > 0 ? exports_[i].serial_size : 0);
    return n;
}

uint64_t Package::export_bytes_total() const {
    uint64_t n = 0;
    for (const auto& e : exports_) n += uint64_t(e.serial_size > 0 ? e.serial_size : 0);
    return n;
}

uint64_t Package::export_body_bytes_used() const {
    uint64_t n = 0;
    for (const ReaderTrace& t : traces_) n += uint64_t(t.max_pos);
    return n;
}

size_t Package::body_bytes_loaded(size_t i) const {
    if (mode_ == Mode::kWhole) return i < exports_.size() ? size_t(exports_[i].serial_size) : 0;
    return i < bodies_.size() ? size_t(bodies_[i].size) : 0;
}

bool Package::export_overrun(size_t i) const {
    return i < traces_.size() && traces_[i].overrun;
}

size_t Package::export_body_bytes_used(size_t i) const {
    return i < traces_.size() ? traces_[i].max_pos : 0;
}

uint64_t Package::file_bytes_read() const {
    const uint64_t raw = file_ && !resting_ ? file_->bytes_read()
                               : (released_ || resting_ ? released_bytes_read_ : file_size_);
    return raw > reread_bytes_ ? raw - reread_bytes_ : 0;
}

void Package::release_bytes() {
    discard_staged_assets();
    decltype(prepared_tags_)().swap(prepared_tags_);
    remember_bytes_read();
    std::vector<uint8_t>().swap(bytes_);
    std::vector<BodyRef>().swap(bodies_);
    body_blocks_.clear();
    std::vector<uint32_t>().swap(body_block_bytes_);
    body_block_used_ = 0;
    std::vector<uint8_t>().swap(scratch_);
    std::vector<uint8_t>().swap(reread_known_);
    blob_.reset();
    file_.reset();
    released_ = true;
}

void Package::rest() {
    if (mode_ != Mode::kStream) return;
    discard_staged_assets();
    if (!released_ && !resting_) release_bodies();
    if (file_ && !resting_) remember_bytes_read();
    file_.reset();
    std::vector<BodyRef>().swap(bodies_);
    std::vector<uint8_t>().swap(scratch_);
    std::vector<uint8_t>().swap(reread_known_);
    resting_ = bodies_released_ = true;
}

bool Package::wake() const {
    if (file_) return true;
    if (!resting_) return false;
    auto file = PackageFile::open(source_path_, &io_error_, *context_);
    if (!file) return false;
    if (file->size() != file_size_ || file->version() != source_version_) {
        file.reset();
        io_error_ = "changed package " + source_path_ + " (errno=" + std::to_string(EIO) + ")";
        errno = EIO;
        return false;
    }
    file_ = std::move(file);
    bodies_.assign(exports_.size(), BodyRef{});
    return true;
}

void (*Package::late_body)(const Package&, size_t) = nullptr;

void Package::keep_bodies(const std::vector<size_t>& exports) {
    if (mode_ == Mode::kWhole || released_ || bodies_released_ || bodies_kept_) return;
    // A copy comes first: the bodies lie in the sections and blocks that go.
    std::vector<std::pair<size_t, std::vector<uint8_t>>> kept;
    kept.reserve(exports.size());
    for (size_t e : exports)
        if (e < bodies_.size())
            if (const BodyRef ref = body(e); ref.data) kept.emplace_back(e, std::vector<uint8_t>(ref.data, ref.data + ref.size));
    decltype(prepared_tags_)().swap(prepared_tags_);
    if (blob_) blob_->release();
    decltype(body_blocks_)().swap(body_blocks_);
    std::vector<uint32_t>().swap(body_block_bytes_);
    body_block_used_ = 0;
    std::vector<uint8_t>().swap(scratch_);
    for (BodyRef& ref : bodies_) ref = BodyRef{};
    size_t bytes = 0;
    for (const auto& row : kept) bytes += row.second.size();
    // One block of the right size. It counts as full, so a late body opens its own.
    if (bytes) {
        body_blocks_.push_back(std::unique_ptr<uint8_t[]>(new uint8_t[bytes]));
        body_block_bytes_.push_back(uint32_t(bytes));
        uint8_t* out = body_blocks_.back().get();
        for (const auto& [e, data] : kept) {
            std::copy(data.begin(), data.end(), out);
            bodies_[e].data = out;
            bodies_[e].size = uint32_t(data.size());
            out += data.size();
        }
    }
    body_block_used_ = summary_.is_me() ? kRunWindow : 256 * 1024;
    bodies_kept_ = true;
}

void Package::release_bodies() {
    decltype(prepared_tags_)().swap(prepared_tags_);
    bodies_kept_ = false;  // each later read is meant from here on
    body_blocks_.clear();
    std::vector<uint32_t>().swap(body_block_bytes_);
    body_block_used_ = 0;
    bodies_released_ = true;
    // The cooked sections are the bulk of a blob's heap; the collision build
    // re-reads the prefixes from the package file, exactly as it does for a
    // package without a blob.
    if (blob_) blob_->release();
    if (bodies_.size() != exports_.size()) bodies_.assign(exports_.size(), BodyRef{});
    for (BodyRef& ref : bodies_) ref = BodyRef{};
    reread_known_.assign(exports_.size(), 0);
    for (size_t i = 0; i < exports_.size() && i < reads_.size(); ++i)
        if (reads_[i]) reread_known_[i] = 1;
}

void Package::remember_bytes_read() {
    if (file_) released_bytes_read_ = file_->bytes_read();
    else if (!released_) released_bytes_read_ = file_size_;
}

Package::Memory Package::memory() const {
    Memory m;
    m.image = bytes_.capacity();
    m.prepared = prepared_tags_.size() * (sizeof(PreparedTag) + 64) + prepared_tags_.bucket_count() * sizeof(void*);
    m.tables = names_.capacity() * sizeof(Name) + imports_.capacity() * sizeof(ImportEntry) +
               exports_.capacity() * sizeof(ExportEntry);
    for (uint32_t n : body_block_bytes_) m.bodies += n;
    m.body_slots = bodies_.capacity() * sizeof(BodyRef) + body_blocks_.capacity() * sizeof(void*);
    m.scratch = scratch_.capacity();
    if (blob_) m.blob = blob_->resident();
    for (const auto& entry : retained_native_exports_) m.retained_native += entry.second.bytes->capacity();
    for (const auto& entry : held_natives_) m.retained_native += entry.second.bytes->capacity();
    return m;
}

#ifdef AMR_TEST_SWITCHES
// Kept bytes that a read has used up, for Package::peek_native_export. Packages die on several threads.
struct UsedExports {
    std::mutex lock;
    std::set<std::pair<const Package*, size_t>> all;
};
static UsedExports& used_exports() {
    static auto& used = *new UsedExports;
    return used;
}
static void note_used_export(const Package* package, size_t index) {
    std::lock_guard<std::mutex> guard(used_exports().lock);
    used_exports().all.emplace(package, index);
}
Package::~Package() {
    auto& used = used_exports();
    std::lock_guard<std::mutex> guard(used.lock);
    used.all.erase(used.all.lower_bound({this, 0}), used.all.upper_bound({this, SIZE_MAX}));
}
#else
static void note_used_export(const Package*, size_t) {}
Package::~Package() = default;
#endif

Name Package::read_name(Reader& r) const {
    int32_t idx = r.i32();
    int32_t num = r.i32();
    if (idx < 0 || size_t(idx) >= names_.size()) {
        r.fail();
        return Name{};
    }
    return Name{names_[size_t(idx)].index, num};
}

Name Package::index_name(int32_t i) const {
    if (i > 0) return exports_[size_t(i - 1)].name;
    if (i < 0) return imports_[size_t(-i - 1)].name;
    return Name{};
}

int32_t Package::index_outer(int32_t i) const {
    if (i > 0) return exports_[size_t(i - 1)].outer;
    if (i < 0) return imports_[size_t(-i - 1)].outer;
    return 0;
}

std::string Package::path_of(int32_t i) const {
    // Keep the original 64-hop limit even when a corrupt outer cycles.
    // The old prepend loop discarded empty leaves but kept empty parents.
    const auto& table = name_table();
    Name chain[64];
    int depth = 0;
    for (; i && depth < 64; i = index_outer(i)) chain[depth++] = index_name(i);
    int leaf = 0;
    while (leaf < depth && !chain[leaf].number && chain[leaf].index < table.size() &&
           table.view(chain[leaf].index).empty()) ++leaf;
    std::string out;
    while (depth > leaf) {
        append_path_name(out, table, chain[--depth]);
        if (depth > leaf) out.push_back('.');
    }
    return out;
}

std::string Package::class_name_of_export(size_t e) const {
    int32_t c = exports_[e].class_index;
    if (c == 0) return "Class";
    return name_table().str(index_name(c));
}

bool Package::read_range(uint64_t offset, void* dst, size_t n) const {
    if (!dst && n) return false;
    if (offset > file_size_ || n > file_size_ - offset) return false;
    if (!bytes_.empty()) {
        std::memcpy(dst, bytes_.data() + offset, n);
        return true;
    }
    if (staged_assets_ && n) {
        const auto& ranges = staged_assets_->ranges;
        auto found = ranges.upper_bound(offset);
        if (found != ranges.begin()) {
            --found;
            const auto start = offset - found->first;
            if (start + n <= found->second.size()) {
                std::memcpy(dst, found->second.data() + start, n);
                return true;
            }
        }
    }
    if (!wake()) return false;
    if (file_->read(offset, dst, n)) return true;
    const int reason = errno;
    if (io_error_.empty()) io_error_ = file_->io_error();
    errno = reason;
    return false;
}

bool Package::promote_native_asset(size_t index) {
    if (!staged_assets_) return false;
    auto candidate = staged_assets_->candidates.extract(index);
    if (!candidate) return false;
    retained_native_exports_.insert(std::move(candidate));
    return true;
}

void Package::discard_staged_assets() { staged_assets_.reset(); }

unsigned AnimationPack::common_index(const std::string& name) {
    if (name == "TdGame") return 0;
    if (name == "TdSharedContent") return 1;
    if (name == "TdSpContent") return 2;
    return shared_count;
}

uint64_t AnimationPack::key(const std::string& name) {
    CacheHash h;
    h.update(name.data(), name.size());
    return h.digest();
}

uint32_t AnimationPack::checksum(Header h, const std::vector<Row>& rows) {
    h.crc = 0;
    return body_blob_crc32(rows.data(), rows.size() * sizeof(Row), body_blob_crc32(&h, sizeof h));
}

bool AnimationPack::open(const std::string& plain, bool shared) {
    *this = AnimationPack{};
    decltype(file_) f(amr::vfs::open_stdio((plain + "/animations.anp").c_str()), &std::fclose);
    if (!f) return false;
    std::setvbuf(f.get(), nullptr, _IONBF, 0);
    const auto id = read_pack_stamp(plain + "/me-boot.id");
    Header h;
    if (id.size() != 64 || std::fread(&h, 1, sizeof h, f.get()) != sizeof h ||
        std::memcmp(h.magic, "ANP1", 4) || h.shared != unsigned(shared) || h.count > max_rows ||
        std::memcmp(h.stamp, id.data(), 64) || std::strlen(body_blob_revision()) != 64 ||
        std::memcmp(h.revision, body_blob_revision(), 64)) return false;
    std::vector<Row> rows(h.count);
    if ((!rows.empty() && std::fread(rows.data(), sizeof(Row), h.count, f.get()) != h.count) ||
        checksum(h, rows) != h.crc || std::fseek(f.get(), 0, SEEK_END)) return false;
    const auto length = std::ftell(f.get());
    const size_t base = sizeof h + rows.size() * sizeof(Row);
    if (length < 0 || uint64_t(length) < base || uint64_t(length) > INT32_MAX) return false;
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        if ((i && !(rows[i-1] < r)) || r.offset < base || uint64_t(r.offset) + r.stored > uint64_t(length) ||
            !r.stored || r.omitted >= r.size || r.stored > r.size - r.omitted || r.start >= r.size ||
            r.mesh > 1 || (r.mesh ? r.omitted : r.start)) return false;
    }
    length_ = uint32_t(length);
    file_ = std::move(f);
    rows_ = std::move(rows);
    header_ = h;
    return true;
}

bool AnimationPack::fetch(const Row& r, std::vector<uint8_t>& bytes) {
    // One forward window, even for an export crossing several blocks. The
    // destination is the retained allocation itself, never a second copy.
    bytes.resize(r.stored);
    for (uint32_t at = r.offset; at < r.offset + r.stored;) {
        if (at < begin_ || at >= end_) {
            if (at != end_) {
                ++seeks;
                if (std::fseek(file_.get(), at, SEEK_SET)) return false;
            }
            window_.resize(std::min<size_t>(window_bytes, length_ - at));
            ++reads;
            if (std::fread(window_.data(), 1, window_.size(), file_.get()) != window_.size()) {
                file_.reset();
                return false;
            }
            begin_ = at;
            end_ = at + uint32_t(window_.size());
        }
        const auto n = std::min(end_ - at, r.offset + r.stored - at);
        std::memcpy(bytes.data() + (at - r.offset), window_.data() + (at - begin_), n);
        at += n;
    }
    return body_blob_crc32(bytes.data(), bytes.size()) == r.crc;
}

bool AnimationPack::retain(Package& p, size_t i, bool sequence, const AnimationPack& chapter) {
    if (!file_ || !chapter.file_ || chapter.header_.shared || p.released() || i >= p.exports().size()) return false;
    const auto slot = common_index(p.name());
    if (header_.shared != (slot < shared_count) ||
        (header_.shared && header_.common[slot] != chapter.header_.common[slot])) return false;
    Row wanted{};
    wanted.package = key(p.name());
    wanted.index = uint32_t(i);
    const auto row = std::lower_bound(rows_.begin(), rows_.end(), wanted);
    if (row == rows_.end() || wanted < *row || row->size != uint32_t(p.exports()[i].serial_size) ||
        row->mesh != unsigned(!sequence)) return false;
    std::vector<uint8_t> bytes;
    if (!fetch(*row, bytes)) return false;
    auto& kept = p.retained_native_exports_.try_emplace(i, std::move(bytes), row->omitted).first->second;
    kept.native_start = row->start;
    ++hits;
    return true;
}

NativeExportEncoder::~NativeExportEncoder() { ZSTD_freeCCtx(context_); }

// These buffers are private, one-shot copies, never written to a cook.
// ME retains hundreds of sequences during prepare. Favor fast lossless
// compression there while preserving the original storage policy elsewhere.
void NativeExportEncoder::compress_if_smaller(std::vector<uint8_t>& bytes, int level) {
    if (!context_) context_ = ZSTD_createCCtx();
    if (!context_) return;
    scratch_.resize(ZSTD_compressBound(bytes.size()));
    const auto size = ZSTD_compressCCtx(context_, scratch_.data(), scratch_.size(),
                                       bytes.data(), bytes.size(), level);
    if (!ZSTD_isError(size) && size < bytes.size())
        bytes = std::vector<uint8_t>(scratch_.begin(), scratch_.begin() + size);
}

bool Package::retain_native_export(size_t index, std::string* error, NativeExportEncoder* encoder) {
    if (error) error->clear();
    if (retained_native_exports_.count(index)) return true;
    if (released_) {
        if (error) *error = "native export was not retained before package release";
        return false;
    }
    std::vector<uint8_t> cooked;
    if (!read_native_export(index, cooked, error)) return false;

    // The animation/mesh decoder still receives the original cooked export.
    // Keep a smaller lossless copy when the native payload compresses.
    const bool mesh = index_name(exports_[index].class_index) == name_table().make("SkeletalMesh");
    const size_t start = mesh ? native_start(index, cooked) : 0;
    if (encoder) encoder->compress_if_smaller(cooked, summary_.is_me() ? 1 : 3);
    retained_native_exports_.emplace(index, RetainedNativeExport{std::move(cooked), 0}).first->second.native_start = start;
    return true;
}

bool Package::retain_native_tail(size_t index, std::vector<uint8_t> cooked, size_t tail,
                                 NativeExportEncoder* encoder) {
    if (released_ || index >= exports_.size() || cooked.empty() ||
        cooked.size() != size_t(exports_[index].serial_size) || tail >= cooked.size()) return false;
    if (tail) cooked = std::vector<uint8_t>(cooked.begin() + tail, cooked.end());
    if (encoder) {
        auto* times = animation_retention;
        if (times) ++times->compressions;
        ActivationCounter compress(times ? &times->compress_us : nullptr);
        encoder->compress_if_smaller(cooked, summary_.is_me() ? 1 : 3);
    }
    retained_native_exports_.try_emplace(index, RetainedNativeExport{std::move(cooked), tail});
    return true;
}

size_t Package::retained_native_export_bytes(size_t index) const {
    const auto it = retained_native_exports_.find(index);
    return it == retained_native_exports_.end() ? 0 : it->second.bytes->capacity();
}

bool Package::peek_native_export(size_t index, size_t size, std::vector<uint8_t>& bytes) const {
    bytes.clear();
    const auto retained = retained_native_exports_.find(index);
#ifdef AMR_TEST_SWITCHES
    // The caller would get nothing, and most callers of this read take that for an asset without the data they want.
    if (retained == retained_native_exports_.end()) {
        std::lock_guard<std::mutex> guard(used_exports().lock);
        if (used_exports().all.count({this, index}))
            throw std::logic_error("a second read of bytes that a closed package kept: " + path_of(int32_t(index) + 1));
    }
#endif
    if (retained == retained_native_exports_.end() || retained->second.omitted_prefix ||
        size > size_t(exports_[index].serial_size)) return false;
    const auto& stored = *retained->second.bytes;
    if (stored.size() == size_t(exports_[index].serial_size)) {
        bytes.assign(stored.begin(), stored.begin() + std::ptrdiff_t(size));
        return true;
    }
    // A stream decodes only the blocks that it needs. The decoder of the full reads would keep its window.
    const std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> decoder(ZSTD_createDCtx(), ZSTD_freeDCtx);
    if (!decoder) return false;
    bytes.resize(size);
    ZSTD_inBuffer in{stored.data(), stored.size(), 0};
    ZSTD_outBuffer out{bytes.data(), size, 0};
    while (out.pos < size) {
        const auto read = in.pos, written = out.pos;
        const auto left = ZSTD_decompressStream(decoder.get(), &out, &in);
        if (ZSTD_isError(left) || (in.pos == read && out.pos == written)) break;
    }
    if (out.pos == size) return true;
    bytes.clear();
    return false;
}

Package::KeptExport Package::share_native_export(size_t index) const {
    const auto it = retained_native_exports_.find(index);
    if (it == retained_native_exports_.end()) return {};
    const auto omitted = it->second.omitted_prefix;
    return {it->second.bytes, size_t(exports_[index].serial_size) - omitted, omitted, it->second.native_start};
}

void Package::drop_native_export(size_t index) const {
    if (retained_native_exports_.erase(index)) note_used_export(this, index);
}

bool Package::read_native_export(size_t index, std::vector<uint8_t>& bytes,
                                 std::string* error, size_t* omitted_prefix) const {
    bytes.clear();
    if (omitted_prefix) *omitted_prefix = 0;
    auto fail = [&](const char* reason) {
        if (error) *error = reason;
        if (released_) report_native_export_error(index, reason);
        return false;
    };
    if (error) error->clear();
    if (index >= exports_.size()) return fail("export index out of range");
    const auto& export_entry = exports_[index];
    if (export_entry.serial_offset < 0 || export_entry.serial_size <= 0)
        return fail("empty native export");
    const auto offset = uint64_t(export_entry.serial_offset);
    const auto size = size_t(export_entry.serial_size);
    if (offset > file_size_ || size > file_size_ - offset)
        return fail("native export range exceeds package size");

    const auto retained = retained_native_exports_.find(index);
    if (retained != retained_native_exports_.end()) {
        const auto prefix = retained->second.omitted_prefix;
        if (prefix && !omitted_prefix) return fail("only the native tail was retained");
        if (omitted_prefix) *omitted_prefix = prefix;
        const auto held = std::move(retained->second.bytes);
        retained_native_exports_.erase(retained);
        note_used_export(this, index);
        auto& stored = *held;
        if (stored.size() == size - prefix) {
            // A decode on another thread may still read them.
            if (held.use_count() == 1) bytes = std::move(stored);
            else bytes = stored;
            return true;
        }
        bytes.resize(size - prefix);
        auto& decoder = context_->native_export_decoder;
        if (!decoder) decoder = std::shared_ptr<ZSTD_DCtx>(ZSTD_createDCtx(), ZSTD_freeDCtx);
        if (!decoder) {
            bytes.clear();
            return fail("cannot allocate retained native export decoder");
        }
        ArrivalZone decompress(ArrivalPhase::Decompress);
        const auto decoded = ZSTD_decompressDCtx(decoder.get(), bytes.data(), bytes.size(),
                                                stored.data(), stored.size());
        if (!ZSTD_isError(decoded) && decoded == size - prefix) return true;
        bytes.clear();
        return fail("invalid retained native export");
    }

    if (released_) return fail("native export is unavailable after package release");
    bytes.resize(size);
    if (!read_range(offset, bytes.data(), size)) {
        bytes.clear();
        return fail("short package read");
    }
    return true;
}

void Package::report_native_export_error(size_t index, const char* reason) const {
    const auto key = name_ + " export " + std::to_string(index + 1);
    auto& errors = context_->native_export_errors;
    if (errors.count(key)) return;
    const auto path = index < exports_.size() ? " " + path_of(int32_t(index) + 1) : "";
    errors.emplace(key, "native asset " + key + path + ": " + reason);
}

std::vector<std::string> take_native_export_errors() {
    auto& errors = owner_package_context().native_export_errors;
    std::vector<std::string> result;
    result.reserve(errors.size());
    for (auto& entry : errors) result.push_back(std::move(entry.second));
    errors.clear();
    return result;
}

}  // namespace amr

namespace amr {
const Package::PreparedTag* Package::prepared_tag(const uint8_t* address) const {
    if (prepared_tags_.empty()) return nullptr;
    auto it = prepared_tags_.find(address);
    return it == prepared_tags_.end() ? nullptr : &it->second;
}
bool Package::transfer_names(NameTransfer& transfer, unsigned& units) {
    auto& owner = owner_package_context();
    const auto& local = name_table();
    const auto names_end = local.size() + names_.size();
    const auto imports_end = names_end + imports_.size();
    const auto end = imports_end + exports_.size();
    auto fix = [&](Name& name) { name.index = transfer.ids.at(name.index); };
    if (!transfer.next) transfer.ids.reserve(local.size());
    while (units && transfer.next < end) {
        const auto i = transfer.next++;
        --units;
        if (i < local.size())
            transfer.ids.push_back(local.in_block() ? owner.names.intern(local.view(uint32_t(i)), transfer.key)
                                                    : owner.names.intern(local.text(uint32_t(i))));
        else if (i < names_end) fix(names_[i - local.size()]);
        else if (i < imports_end) {
            auto& im = imports_[i - names_end];
            fix(im.class_package);
            fix(im.class_name);
            fix(im.name);
        } else fix(exports_[i - imports_end].name);
    }
    if (transfer.next != end) return false;
    fix(fname_);
    tag_types_.reset();
    context_ = &owner;
    if (file_) file_->use_context(owner);
    if (blob_) blob_->use_context(owner);
    return true;
}

void Package::adopt_prepared() {
    auto& owner = owner_package_context();
    const NameTable& source = name_table();
    std::vector<uint32_t> relocation(source.size());
    std::string key;
    for (size_t i = 0; i < source.size(); ++i) relocation[i] = owner.names.intern(source.view(uint32_t(i)), key);
    auto fix = [&](Name& n) { n.index = relocation.at(n.index); };
    fix(fname_);
    for (auto& n : names_) fix(n);
    for (auto& im : imports_) { fix(im.class_package); fix(im.class_name); fix(im.name); }
    for (auto& ex : exports_) fix(ex.name);
    for (auto& kv : prepared_tags_) { fix(kv.second.name); fix(kv.second.type); }
    tag_types_.reset();
    context_ = &owner;
    if (file_) file_->use_context(owner);
    if (blob_) blob_->use_context(owner);
}
bool Package::prepare_tags(std::string* error, size_t budget) {
    std::vector<std::pair<const uint8_t*, PreparedTag>> trial;
    trial.reserve(16);
    const Name structure = name_table().make("StructProperty"), boolean = name_table().make("BoolProperty"),
               byte = name_table().make("ByteProperty");
    for (size_t e = 0; e < exports_.size(); ++e) {
        // Field/code packages are kept on the established owner path. Stage 2
        // must never silently execute a new field layout from a worker.
        if (class_name_of_export(e) == "Package") continue;
        if (export_is_field(e)) { *error = "stage2 requires instance-only level packages: " + class_name_of_export(e); return false; }
        Reader body = export_reader(e);
        if (!io_error_.empty()) { *error = io_error_; return false; }
        if (summary_.has_state_frame(exports_[e].object_flags)) {
            const int32_t node = body.i32(); body.i32(); body.u64(); body.skip(summary_.latent_bytes());
            const int32_t count = body.i32();
            if (count < 0 || count > 4096) continue;
            body.skip(size_t(count) * 12); if (node) body.i32();
        }
        body.i32(); // NetIndex. Component template words are tried below.
        if (!body.ok()) continue;
        const size_t after = body.pos();
        for (size_t off : {size_t(0), size_t(4), size_t(8), size_t(12), size_t(16)}) {
            Reader r = body; r.seek(after + off);
            trial.clear();
            for (int count = 0; r.ok() && count < 100000; ++count) {
                const uint8_t* start = r.here(); const size_t at = r.pos();
                PreparedTag tag; tag.name = read_name(r);
                if (tag.name.none() && r.ok()) {
                    trial.emplace_back(start, tag);
                    for (const auto& row : trial) prepared_tags_.emplace(row);
                    break;
                }
                tag.type = read_name(r); tag.size = r.i32(); tag.array_index = r.i32();
                if (tag.type == structure || (!summary_.is_me() && tag.type == byte)) read_name(r);
                else if (tag.type == boolean) tag.boolean = summary_.read_bool_tag(r);
                if (!r.ok() || tag.size < 0 || size_t(tag.size) > r.remaining()) break;
                const std::string type = name_table().str(tag.type);
                if (type.size() < 8 || type.substr(type.size()-8) != "Property") break;
                tag.value_offset = r.pos() - at;
                trial.emplace_back(start, tag); r.skip(size_t(tag.size));
                if (trial.size() > budget / (sizeof(PreparedTag) + 64)) {
                    *error = "stage2 tag arena budget"; return false;
                }
            }
        }
        if (e % 64 != 0 && e+1 != exports_.size()) continue;
        const Memory m = memory();
        if (m.total() > budget) {
            *error = "stage2 package arena budget"; return false;
        }
    }
    return true;
}

bool sources_slow = std::getenv("ME_SOURCES_SLOW") != nullptr;

bool Package::holds_level(uint64_t* rows) const {
    if (holds_level_ && !sources_slow) return *holds_level_;
    const Name world = name_table().make("World");
    const auto is_world = [&](const ImportEntry& entry) { return entry.name == world; };
    uint64_t read = 0;
    // Most packages without a level do not name the class either. Their many exports need no look.
    bool found = sources_slow;
    if (!found) {
        found = std::any_of(imports_.begin(), imports_.end(), is_world);
        read += imports_.size();
    }
    if (found) found = std::any_of(exports_.begin(), exports_.end(), [&](const ExportEntry& entry) {
        const uint32_t import = uint32_t(~entry.class_index);
        ++read;
        return entry.class_index < 0 && import < imports_.size() && is_world(imports_[import]);
    });
    if (rows) *rows += read;
    holds_level_ = found;
    return found;
}
} // namespace amr
