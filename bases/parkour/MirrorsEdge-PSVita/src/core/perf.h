// Cheap per-category counters and timers for the console runs.
//
// Every site is a no-op unless `perf::on` is set, which the Vita app does when
// ux0:data/amr/run.cfg contains `profile 1`. The clocks are the C library's
// process clock (microseconds on newlib and on the host), so a category is a
// sum of wall time inside that section, nested sections included. The counts
// are exact: they are incremented once per site visit either way.
#pragma once

#include <atomic>
#include <cstdint>
#include <chrono>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#endif
#include <ctime>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace amr {
namespace perf {

// Kept in one list so the report and the reset walk the same order.
#define AMR_PERF_CATEGORIES(X)     \
    X(ActorIteration, "actor iteration") \
    X(VmDispatch, "vm dispatch") \
    X(AudioMix, "audio mix") \
    X(StreamVolumes, "stream volumes") \
    X(NativeCore, "native Core") \
    X(NativeEngine, "native Engine") \
    X(NativeGame, "native game") \
    X(NativeAnim, "native animation") \
    X(NativeAudio, "native audio") \
    X(NativeKismet, "native sequence") \
    X(NativeCamera, "native camera") \
    X(Tick, "world tick")          \
    X(Streaming, "streaming")      \
    X(Io, "package read")          \
    X(ActorEvents, "actor Tick")   \
    X(Pawn, "pawn physics")        \
    X(State, "state code")         \
    X(Timers, "actor timers")      \
    X(Player, "player tick")       \
    X(AnimTree, "anim tree")       \
    X(Kismet, "kismet")            \
    X(Matinee, "matinee")          \
    X(VmCalls, "vm calls")         \
    X(NativeCalls, "native calls") \
    X(VmFrames, "vm frames built") \
    X(Vm, "vm call")               \
    X(FindFunction, "find_function") \
    X(FindProp, "find_prop")       \
    X(PropOf, "prop_of")           \
    X(NameMake, "name make")       \
    X(KismetScan, "kismet scan")   \
    X(KismetFind, "kismet find_prop") \
    X(KismetName, "kismet name")   \
    X(MatineeTrack, "matinee track") \
    X(MatineeFind, "matinee find_prop") \
    X(MatineeName, "matinee name") \
    X(Collision, "collision query") \
    X(MoveFloor, "move floor")     \
    X(MoveSlide, "move slide")     \
    X(MoveActors, "move actors")   \
    X(ActorTouch, "actor touch")   \
    X(PhysWalk, "walk/fall")       \
    X(Rotate, "desired rotation")  \
    X(TraceBody, "trace body")     \
    X(ActorTrace, "actor trace")   \
    X(TraceCandidate, "trace candidate") \
    X(ActorShape, "actor shape")   \
    X(Load, "package load")        \
    X(Link, "link")                \
    X(Instantiate, "instantiate")  \
    X(CollisionBuild, "collision build") \
    X(CollisionFinalize, "collision finalize") \
    X(MeshParse, "mesh parse")     \
    X(InstanceBody, "instance body") \
    X(InstanceBodyRead, "instance body read") \
    X(InstanceTags, "instance tags") \
    X(InstanceDefaults, "struct defaults") \
    X(InstanceCopy, "instance copy") \
    X(InstanceReset, "instance reset") \
    X(InstanceFloor, "instance floor") \
    X(NodeSearch, "node search")   \
    X(ReachWalk, "walk to a place")

enum Category : int {
#define AMR_PERF_ENUM(name, text) k##name,
    AMR_PERF_CATEGORIES(AMR_PERF_ENUM)
#undef AMR_PERF_ENUM
    kCategoryCount
};

struct Row {
    uint64_t calls = 0;
    uint64_t us = 0;
};

inline const char* name(Category c);

// Exclusive wall-clock accounting, confined to the authoritative game thread.
// Every child scope pauses its parent, including re-entrant VM/native scopes.
// Enabled only for ticks; startup and diagnostic logging are excluded.
// The flags do not publish profiler data.
class ProfileFlag {
public:
    constexpr ProfileFlag(bool initial) : value_(initial) {}
    operator bool() const { return value_.load(std::memory_order_relaxed); }
    ProfileFlag& operator=(bool value) {
        value_.store(value, std::memory_order_relaxed);
        return *this;
    }
private:
    std::atomic<bool> value_;
};

inline ProfileFlag exclusive_on{false};
struct ExclusiveRow { uint64_t calls = 0, ns = 0; };
inline ExclusiveRow exclusive_rows[kCategoryCount];
inline uint64_t exclusive_reads = 0;
inline uint64_t bench_now() {
#ifdef __vita__
    return sceKernelGetProcessTimeWide() * 1000ull;
#else
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}
inline uint64_t exclusive_now() {
    ++exclusive_reads;
    return bench_now();
}

// Only simulation entry points opt into these inclusive timers. Re-entry
// into the same phase shares its outer timer (e.g. VM -> native -> VM).
enum RootPhase {
    RootWorld, RootScript, RootAudio, RootAnimTree, RootCollision, RootKismet,
    RootParticle, RootUi, RootFight, RootStreaming,
    // Native parts of the pawns and their controllers. RootPawn is what is left
    // of their tick, RootWorld what is left of all the other actors.
    RootPawn, RootMove, RootSpecial, RootSight, RootFocus, RootAim, RootState, RootPlayer, RootManager,
    RootPose,  // reading clips and blending bones, whoever asks
    RootCount
};
struct RootTick {
    uint64_t ns[RootCount]{};
    // Without the zones opened inside: these add up to the outermost zones.
    uint64_t own[RootCount]{};
    uint64_t* inner = nullptr;  // where the open zone adds up the ones inside it
    unsigned calls[RootCount]{};
    unsigned active = 0;
};
inline thread_local RootTick* root_tick = nullptr;
// A platform probe: called where a timed phase opens and closes, outside its
// own time. Null unless a switch asks for one.
inline void (*root_border)(int phase, bool enter) = nullptr;
#ifndef __vita__
// Host tools can count something else than time, such as instructions, and
// see each outermost phase end. The streaming phase keeps the clock.
inline uint64_t (*root_clock)() = nullptr;
inline void (*root_ended)(RootPhase phase, uint64_t cost) = nullptr;
#endif
// Set before play. Off, only the streaming phase is timed: its budget reads it.
inline bool phase_timers = true;

struct RootTickScope {
    explicit RootTickScope(RootTick* sample) : previous(root_tick) { root_tick = sample; }
    ~RootTickScope() { root_tick = previous; }
    RootTickScope(const RootTickScope&) = delete;
    RootTickScope& operator=(const RootTickScope&) = delete;
    RootTick* previous;
};

template<RootPhase Phase>
class RootZone {
    static constexpr unsigned mask = 1u << Phase;
    RootTick* sample_ = nullptr;
    uint64_t start_ = 0, inner_ = 0;
    uint64_t* outer_ = nullptr;
    static uint64_t now() {
#ifndef __vita__
        if (Phase != RootStreaming && root_clock) return root_clock();
#endif
        return bench_now();
    }

public:
    explicit RootZone(bool when = true) {
        if (!when) return;
        if (Phase != RootStreaming && !phase_timers) return;
        auto* sample = root_tick;
        if (!sample || (sample->active & mask)) return;
        sample_ = sample;
        sample_->active |= mask;
        outer_ = std::exchange(sample_->inner, &inner_);
        if (root_border) root_border(Phase, true);
        start_ = now();
    }
    ~RootZone() {
        if (!sample_) return;
        const uint64_t cost = now() - start_;
        sample_->ns[Phase] += cost;
        sample_->own[Phase] += cost - inner_;
        if (outer_) *outer_ += cost;
        sample_->inner = outer_;
        ++sample_->calls[Phase];
        sample_->active &= ~mask;
        if (root_border) root_border(Phase, false);
#ifndef __vita__
        if (root_ended) root_ended(Phase, cost);
#endif
    }
    RootZone(const RootZone&) = delete;
    RootZone& operator=(const RootZone&) = delete;
};

struct ExclusiveZone;
inline ExclusiveZone* exclusive_top = nullptr;
struct ExclusiveZone {
    Category c;
    ExclusiveZone* parent = nullptr;
    uint64_t start = 0, child = 0;
    bool active;
#ifndef __vita__
    ExclusiveRow* detail;
    ExclusiveRow* root_detail;
    explicit ExclusiveZone(Category cat, ExclusiveRow* d = nullptr, ExclusiveRow* root = nullptr)
        : c(cat), active(exclusive_on), detail(d), root_detail(root) {
#else
    explicit ExclusiveZone(Category cat) : c(cat), active(exclusive_on) {
#endif
        if (active) { parent = exclusive_top; exclusive_top = this; start = exclusive_now(); }
    }
    ~ExclusiveZone() {
        if (!active) return;
        const uint64_t elapsed = exclusive_now() - start;
        auto& row = exclusive_rows[c];
        const uint64_t self = elapsed - child;
        ++row.calls; row.ns += self;
#ifndef __vita__
        if (detail) { ++detail->calls; detail->ns += self; }
        if (root_detail) { ++root_detail->calls; root_detail->ns += self; }
#endif
        exclusive_top = parent;
        if (parent) parent->child += elapsed;
    }
    ExclusiveZone(const ExclusiveZone&) = delete;
    ExclusiveZone& operator=(const ExclusiveZone&) = delete;
};
inline void reset_exclusive() {
    for (auto& r : exclusive_rows) r = {};
    exclusive_reads = 0;
}
template<class Log> inline void report_exclusive(Log log, int ticks) {
    log("exclusive wall: category total-ms ms/tick calls ns/call (children excluded)");
    for (int c = 0; c < kCategoryCount; ++c) {
        const auto& r = exclusive_rows[c];
        if (r.calls) log("exclusive %-18s %.6f %.6f %llu %.1f", name(Category(c)),
            double(r.ns)/1e6, ticks > 0 ? double(r.ns)/1e6/ticks : 0.0,
            static_cast<unsigned long long>(r.calls), double(r.ns)/r.calls);
    }
    log("exclusive clock reads %llu; instrumentation included; single game thread",
        static_cast<unsigned long long>(exclusive_reads));
}

inline ProfileFlag on{false};
inline Row rows[kCategoryCount];
inline uint64_t alloc_calls = 0;
inline uint64_t alloc_bytes = 0;
// Tick-only C++ allocations; lifetime alloc_* also includes startup and mixing.
inline uint64_t tick_alloc_calls = 0;
inline uint64_t tick_alloc_bytes = 0;
// Optional platform probe, called once before/after each world tick, not per
// actor. Null on hosts and on Vita unless run.cfg explicitly requests PMU.
inline void (*tick_probe)(bool begin) = nullptr;
struct TickProbeScope {
    TickProbeScope() { if (tick_probe) tick_probe(true); }
    ~TickProbeScope() { if (tick_probe) tick_probe(false); }
};
inline uint64_t now_calls = 0;  // clock reads, to price the instrumentation itself

inline uint64_t cpu_now_us() {
    return uint64_t(clock()) * (1000000ull / uint64_t(CLOCKS_PER_SEC));
}

inline uint64_t now_us() {
    if (on) ++now_calls;
    return cpu_now_us();
}

inline void bump(Category c) { ++rows[c].calls; }

inline void add_us(Category c, uint64_t us) {
    Row& r = rows[c];
    ++r.calls;
    r.us += us;
}

// Times its scope when profiling is on; free otherwise.
struct Zone {
    Category c;
    ExclusiveZone exclusive;
    bool active;
    uint64_t t0;
    explicit Zone(Category cat)
        : c(cat), exclusive(cat), active(on), t0(active ? now_us() : 0) {}
    ~Zone() {
        if (active) add_us(c, now_us() - t0);
    }
};

// Only World::tick needs allocation snapshots. Keep them out of Zone, whose
// small off-path is instantiated in every actor/event/track hot loop.
struct TickAllocScope {
    bool active;
    uint64_t a0, b0;
    TickAllocScope() : active(on), a0(on ? alloc_calls : 0), b0(on ? alloc_bytes : 0) {}
    ~TickAllocScope() {
        if (active) {
            tick_alloc_calls += alloc_calls - a0;
            tick_alloc_bytes += alloc_bytes - b0;
        }
    }
};

// One native function's share of the tick, keyed by the function pointer (the
// path text is copied once, so the report outlives the linker).
struct NativeRow {
    std::string path;
    uint64_t calls = 0;
    uint64_t us = 0;
};
inline std::vector<NativeRow> natives;
inline std::unordered_map<const void*, size_t> native_slot;

// One entry per running native, so a native's time is its own body: the time
// its nested natives took is subtracted before it is recorded. Without this,
// an operator whose operand calls a function is credited with the whole call.
struct NativeFrame {
    uint64_t t0 = 0;
    uint64_t child_us = 0;
};
inline std::vector<NativeFrame> native_stack;

// Called with the time a native took, microseconds; `path` is only built when
// the function is seen for the first time.
template <class PathFn>
inline void note_native(const void* key, PathFn path, uint64_t us) {
    auto it = native_slot.find(key);
    if (it == native_slot.end()) {
        it = native_slot.emplace(key, natives.size()).first;
        natives.push_back(NativeRow{path(), 0, 0});
    }
    NativeRow& r = natives[it->second];
    ++r.calls;
    r.us += us;
}

inline void reset() {
    for (Row& r : rows) r = Row{};
    natives.clear();
    native_slot.clear();
    native_stack.clear();
    alloc_calls = alloc_bytes = now_calls = 0;
    tick_alloc_calls = tick_alloc_bytes = 0;
}

// Times one script-function or native call and records its self time (nested
// calls of either kind are subtracted). Used by Vm::call and Vm::call_function
// for script bodies, and by Vm::run_native.
template <class PathFn>
struct CallScope {
    const void* key;
    PathFn path;
    bool active;
    explicit CallScope(const void* k, PathFn p) : key(k), path(p), active(on) {
        if (active) native_stack.push_back(NativeFrame{now_us(), 0});
    }
    ~CallScope() {
        if (!active) return;
        const NativeFrame top = native_stack.back();
        native_stack.pop_back();
        const uint64_t total = now_us() - top.t0;
        note_native(key, path, total - top.child_us);
        if (!native_stack.empty()) native_stack.back().child_us += total;
    }
};

template <class PathFn>
inline CallScope<PathFn> make_call_scope(const void* key, PathFn path) {
    return CallScope<PathFn>(key, path);
}

inline const char* name(Category c) {
    static const char* const kNames[] = {
#define AMR_PERF_NAME(name, text) text,
        AMR_PERF_CATEGORIES(AMR_PERF_NAME)
#undef AMR_PERF_NAME
    };
    return kNames[c];
}

}  // namespace perf
}  // namespace amr
