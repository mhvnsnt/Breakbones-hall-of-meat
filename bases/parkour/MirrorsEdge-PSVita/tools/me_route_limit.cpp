#include "me_route_limit.h"
#include "core/me_campaign.h"
#include "core/work_counts.h"
#include <algorithm>
#include <cstdint>
#include <charconv>
#include <cstring>
#include <limits>
#include <cstdlib>
#include <stdexcept>
#include <atomic>
#include <new>
#ifdef __APPLE__
#include <malloc/malloc.h>
#elif defined(__linux__)
#include <malloc.h>
#endif

namespace {
inline size_t live_bytes() {
#ifdef __APPLE__
    malloc_statistics_t stats{};
    malloc_zone_statistics(nullptr,&stats);
    return stats.size_in_use;
#elif defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2,33)
    const auto stats = mallinfo2();
    return stats.uordblks + stats.hblkhd;
#else
    const auto stats = mallinfo();
    return stats.uordblks + stats.hblkhd;
#endif
#else
    throw std::runtime_error("heap accounting requires Darwin or glibc");
#endif
}

#if defined(__APPLE__) || defined(__GLIBC__)
size_t usable(void* p) {
#ifdef __APPLE__
    return malloc_size(p);
#else
    return malloc_usable_size(p);
#endif
}
#endif

// Fit to the four swaps without a geometry preload. During live play the
// renderer also holds LOD indices in newlib through E3. Later zones used
// separate kernel blocks for those indices on the calibration device.
size_t scaled(size_t bytes) { return uint64_t(bytes)*844/1000; }
size_t renderer(int zone) { return zone <= 3 ? 25500000 : 9300000; }
constexpr size_t console_budget = 268394496 - 17759086;

// Anchor in allocator statistics every tick to include direct C allocations.
// Between ticks account for C++ blocks, including temporary streaming arrays
// created and freed in one tick. Only this executable links the replacements.
std::atomic<bool> tracking{false}, rejected{false};
std::atomic<int64_t> live{0};
std::atomic<size_t> peak{0}, limit{0}, extra{0};
std::atomic<int> tick{0}, active{-1};
std::atomic<FILE*> output{nullptr};
std::atomic<const amr::campaign::Checkpoint*> last_checkpoint{nullptr};

void row(int frame, int zone, int next, const char* phase, const char* checkpoint,
         size_t host, size_t host_peak, size_t used, size_t high, size_t request) {
    auto* out = output.load();
    std::fprintf(out,"%d\t%d\t%d\t%s\t%s\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\n",
                 frame,zone,next,phase,checkpoint,host,host_peak,used,high,limit.load(),request);
    std::fflush(out);
    std::fprintf(stderr,"heap frame=%d E%d next=%d %s %s host=%zu vita=%zu peak=%zu cap=%zu request=%zu\n",
                 frame,zone,next,phase,checkpoint,host,used,high,limit.load(),request);
}

#if defined(__APPLE__) || defined(__GLIBC__)
void* allocate(size_t n, size_t align = 0) {
    AMR_COUNT_WORK(++n->allocations);
    void* p = nullptr;
    if (n == 0) n = 1;
    if (!align) p = std::malloc(n);
    else if (posix_memalign(&p,align,n)) p = nullptr;
    if (!p) throw std::bad_alloc();
    if (tracking.load(std::memory_order_relaxed)) {
        const auto block = int64_t(usable(p));
        const auto before = live.fetch_add(block);
        const size_t bytes = size_t(std::max<int64_t>(0,before + block));
        auto old = peak.load();
        while (old < bytes && !peak.compare_exchange_weak(old,bytes)) {}
        if (scaled(bytes) + extra.load() <= limit.load()) return p;
        // Recheck the crossing against the actual allocator. A C-side free
        // since the tick started can otherwise produce a false rejection.
        const size_t actual = live_bytes();
        const size_t projected = scaled(actual) + extra.load();
        if (projected > limit.load() && tracking.exchange(false)) {
            // Disarm before logging or unwinding. Latch even if a nothrow
            // caller consumes the allocation failure and tries a fallback.
            rejected = true;
            std::free(p);
            const size_t used = actual - std::min(actual,size_t(block));
            const auto* cp = last_checkpoint.load();
            const int next = cp && int(cp->zone) != active.load() ? int(cp->zone) : -1;
            row(tick,active,next,"reject",cp ? cp->name.c_str() : "-",used,actual,
                scaled(used)+extra.load(),projected,n);
            throw std::bad_alloc();
        }
        live = int64_t(actual);
        peak = std::max(actual,old);
    }
    return p;
}
void release(void* p) noexcept {
    if (p && tracking.load(std::memory_order_relaxed)) live.fetch_sub(int64_t(usable(p)));
    std::free(p);
}
#endif
} // namespace

#if defined(__APPLE__) || defined(__GLIBC__)
#define ROUTE_ALLOCATORS(OP, DEL) \
void* operator OP(size_t n) { return allocate(n); } \
void* operator OP(size_t n, std::align_val_t a) { return allocate(n,size_t(a)); } \
void operator DEL(void* p) noexcept { release(p); } \
void operator DEL(void* p,size_t) noexcept { release(p); } \
void operator DEL(void* p,std::align_val_t) noexcept { release(p); } \
void operator DEL(void* p,size_t,std::align_val_t) noexcept { release(p); }
ROUTE_ALLOCATORS(new,delete)
ROUTE_ALLOCATORS(new[],delete[])
#undef ROUTE_ALLOCATORS
#endif

RouteLimit::RouteLimit(const std::string& table) {
    const char* mode = std::getenv("ME_ROUTE_LIMIT");
    if (!mode) return;
    if (std::getenv("ME_ROUTE_HEAP") || std::getenv("ME_ROUTE_DRAWS"))
        throw std::runtime_error("measure without the heap census or host draw buffers");
    if (!std::strcmp(mode,"measure")) max_bytes = std::numeric_limits<size_t>::max();
    else if (!std::strcmp(mode,"console")) max_bytes = console_budget;
    else {
        const char* end = mode + std::strlen(mode);
        auto parsed = std::from_chars(mode,end,max_bytes);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !max_bytes)
            throw std::runtime_error("ME_ROUTE_LIMIT expects measure, console or a positive byte count");
    }
    file = std::fopen((table+".limit.tsv").c_str(),"w");
    if (!file) throw std::runtime_error("cannot open limit table");
    std::fprintf(file,"frame\tzone\tnext\tphase\tcheckpoint\thost_used\thost_peak\tvita_used\tvita_peak\tlimit\trequest\n");
    output = file;
    limit = max_bytes;
    rejected = false;
    peak = 0;
}

RouteLimit::~RouteLimit() {
    if (file) {
        tracking = false;
        output = nullptr;
        std::fclose(file);
    }
}

void RouteLimit::sample(int frame, int zone, const std::string& checkpoint, int next, bool end) {
    if (!file) return;
    if (rejected) throw std::bad_alloc();
    const auto host = live_bytes();
    live = int64_t(host);
    const auto high = std::max(host,peak.exchange(host));
    const bool enter = previous != zone;
    // The E2 geometry was prefetched while still playing the first roofs.
    // Other swap_heap samples precede the next read, after renderer teardown.
    const size_t resident = next < 0 ? renderer(zone) : (zone == 0 && next == 2 ? 45849528 : 0);
    const size_t used = scaled(host) + resident;
    if (enter) zone_high = host_high = 0;
    host_high = std::max(host_high,high);
    zone_high = std::max({zone_high,used,scaled(high)+renderer(zone)});
    const bool over = zone_high > max_bytes;
    if (enter || next >= 0 || end || over || frame%1800 == 0) {
        row(frame,zone,next,over ? "over" : end ? "end" : next >= 0 ? "swap" : enter ? "enter" : "play",
            checkpoint.c_str(),host,host_high,used,zone_high,0);
        if (std::ferror(file)) throw std::runtime_error("cannot write limit table");
    }
    if (over) {
        tracking = false;
        throw std::bad_alloc();
    }
    previous = zone;
    // Publish immutable campaign data, never a pointer into a temporary view.
    const auto* chapter = amr::campaign::chapter_for_id("SP01b");
    last_checkpoint = chapter ? chapter->checkpoint(checkpoint) : nullptr;
    tick = frame + 1;
    active = zone;
    extra = resident;
    tracking = !end;
}
