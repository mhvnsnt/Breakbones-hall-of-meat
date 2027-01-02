#include "me_route_cost.h"
#include "me_cache_model.h"
#include "core/actor_collision.h"
#include "core/spawn_cost.h"
#include "core/world.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <thread>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <pthread.h>
#endif

using namespace amr;

#if defined(__APPLE__) && defined(__aarch64__)
extern "C" int thread_selfcounts(int type, void* buffer, size_t size);

namespace {
using Stack = std::vector<uintptr_t>;
constexpr size_t kDepth = 48;

uint64_t g_reads = 0, g_read_cost = 0;

uint64_t raw_instructions() {
    uint64_t counts[2] = {};
    if (thread_selfcounts(1, counts, sizeof counts)) throw std::runtime_error("no thread counters");
    return counts[0];
}

// A read is a system call and counts itself. Take it out, so that a tick
// with many phases does not look dearer than one with few.
uint64_t instructions() { return raw_instructions() - g_reads++ * g_read_cost; }

void calibrate() {
    g_read_cost = ~0ull;
    for (int i = 0; i < 2000; ++i) {
        const auto first = raw_instructions();
        g_read_cost = std::min(g_read_cost, raw_instructions() - first);
    }
    g_reads = 0;
    std::fprintf(stderr, "route cost: one read takes %llu instructions, not counted\n",
                 static_cast<unsigned long long>(g_read_cost));
}

struct Range {
    int from = 0, to = -1;
    bool has(int frame) const { return frame >= from && frame < to; }
    explicit Range(const char* text) {
        if (text && std::sscanf(text, "%d:%d", &from, &to) != 2)
            throw std::runtime_error("expected FROM:TO frames");
    }
};

// Apple's ABI keeps the frame pointer chain in every build.
void walk(uintptr_t fp, uintptr_t low, uintptr_t high, uintptr_t* out, size_t& count) {
    while (count < kDepth && fp >= low && fp + 16 <= high && !(fp & 7)) {
        const auto* frame = reinterpret_cast<const uintptr_t*>(fp);
        out[count++] = frame[1] & 0x7fffffffffff;
        if (frame[0] <= fp) break;
        fp = frame[0];
    }
}

void save(const std::string& path, const std::map<Stack, std::pair<uint64_t, uint64_t>>& rows) {
    std::unique_ptr<FILE, decltype(&std::fclose)> out(std::fopen(path.c_str(), "w"), std::fclose);
    if (!out) throw std::runtime_error("cannot open " + path);
    std::fprintf(out.get(), "slide\t%lx\n", static_cast<unsigned long>(_dyld_get_image_vmaddr_slide(0)));
    for (const auto& [stack, sum] : rows) {
        std::fprintf(out.get(), "%llu\t%llu\t", static_cast<unsigned long long>(sum.first),
                     static_cast<unsigned long long>(sum.second));
        for (auto pc : stack) std::fprintf(out.get(), "%lx ", static_cast<unsigned long>(pc));
        std::fputc('\n', out.get());
    }
}
}  // namespace

struct RouteCost::Impl {
    std::string table;
    std::unique_ptr<FILE, decltype(&std::fclose)> out{nullptr, std::fclose};
    std::unique_ptr<FILE, decltype(&std::fclose)> parts{nullptr, std::fclose};
    Range stacks{std::getenv("ME_ROUTE_COST_STACKS")}, samples{std::getenv("ME_ROUTE_COST_SAMPLES")},
        cache{std::getenv("ME_ROUTE_COST_CACHE")};
    int cached = 0;
    // ME_ROUTE_COST_PART=N: the samples are those of one part of the capture.
    const int sample_part = std::getenv("ME_ROUTE_COST_PART") ? std::atoi(std::getenv("ME_ROUTE_COST_PART")) : -1;
    std::map<Stack, std::pair<uint64_t, uint64_t>> queries, sampled, pending;
    // Only the ticks whose collision costs this many instructions keep their stacks.
    uint64_t over = std::getenv("ME_ROUTE_COST_OVER") ? std::strtoull(std::getenv("ME_ROUTE_COST_OVER"), nullptr, 10) : 0;
    int slow = 0;
    perf::RootTick phases;
    std::unique_ptr<perf::RootTickScope> scope;
    uint64_t start = 0;
    uintptr_t low = 0, high = 0;
    int frame = 0;

    std::atomic<bool> inside{false}, stop{false};
    std::thread sampler;
    static Impl* self;

    static void ended(perf::RootPhase phase, uint64_t cost) {
        if (phase != perf::RootCollision || !self->stacks.has(self->frame)) return;
        uintptr_t pcs[kDepth];
        size_t count = 0;
        walk(reinterpret_cast<uintptr_t>(__builtin_frame_address(0)), self->low, self->high, pcs, count);
        auto& row = self->pending[Stack(pcs, pcs + count)];
        ++row.first;
        row.second += cost;
    }

    void sample(thread_act_t game) {
        std::vector<Stack> taken;
        while (!stop) {
            std::this_thread::sleep_for(std::chrono::microseconds(50));
            if (!inside) continue;
            uintptr_t pcs[kDepth];
            size_t count = 0;
            // Nothing may allocate while the game thread is suspended.
            if (thread_suspend(game) != KERN_SUCCESS) continue;
            if (inside) {
                arm_thread_state64_t state;
                mach_msg_type_number_t size = ARM_THREAD_STATE64_COUNT;
                if (thread_get_state(game, ARM_THREAD_STATE64, reinterpret_cast<thread_state_t>(&state), &size) ==
                    KERN_SUCCESS) {
                    pcs[count++] = arm_thread_state64_get_pc(state);
                    walk(arm_thread_state64_get_fp(state), low, high, pcs, count);
                }
            }
            thread_resume(game);
            if (count) taken.emplace_back(pcs, pcs + count);
        }
        for (auto& stack : taken) {
            auto& row = sampled[stack];
            ++row.first;
            ++row.second;
        }
    }
    ~Impl() {
        stop = true;
        if (sampler.joinable()) sampler.join();
        perf::root_ended = nullptr;
        perf::root_clock = nullptr;
        cache_model::save(table + ".cache", cached);
        if (!queries.empty()) {
            save(table + ".stacks", queries);
            std::fprintf(stderr, "stacks of %d ticks\n", slow);
        }
        if (!sampled.empty()) save(table + ".samples", sampled);
    }
};
RouteCost::Impl* RouteCost::Impl::self = nullptr;

RouteCost::RouteCost(const std::string& table) {
    if (!std::getenv("ME_ROUTE_COST")) return;
    impl = std::make_unique<Impl>();
    impl->table = table;
    impl->out.reset(std::fopen((table + ".cost.tsv").c_str(), "w"));
    if (!impl->out) throw std::runtime_error("cannot open the cost table");
    std::fputs("frame\tzone\tcheckpoint\ttick\tworld\tscript\tanimation\tcollision\tkismet\tcollision_calls\tsteps\tactors\thash\n",
               impl->out.get());
    impl->high = reinterpret_cast<uintptr_t>(pthread_get_stackaddr_np(pthread_self()));
    impl->low = impl->high - pthread_get_stacksize_np(pthread_self());
    Impl::self = impl.get();
    if (impl->cache.to > impl->cache.from && !cache_model::built())
        throw std::runtime_error("ME_ROUTE_COST_CACHE needs a build with -DME_CACHE_MODEL=ON");
    calibrate();
    perf::root_clock = instructions;
    perf::root_ended = Impl::ended;
    if (impl->samples.to > impl->samples.from) {
        // The phases would show up in the samples with their system calls.
        perf::root_clock = [] { return uint64_t(0); };
        perf::root_ended = nullptr;
        const auto game = mach_thread_self();
        impl->sampler = std::thread([this, game] { impl->sample(game); });
    }
}
RouteCost::~RouteCost() = default;

void RouteCost::prepare(World& world) {
    if (impl) world.configure_touch_broadphase(TouchBroadphaseMode::On);
}

void RouteCost::begin(int frame) {
    if (!impl) return;
    impl->frame = frame;
    impl->phases = {};
    impl->scope = std::make_unique<perf::RootTickScope>(&impl->phases);
    impl->inside = impl->samples.has(frame) && impl->sample_part < 0;
    if (impl->cache.has(frame)) {
        ++impl->cached;
        cache_model::begin();
    }
    impl->start = instructions();
}

void RouteCost::end(World& w, int frame, int zone, const std::string& checkpoint) {
    if (!impl) return;
    const uint64_t cost = instructions() - impl->start;
    cache_model::end();
    impl->inside = false;
    impl->scope.reset();
    // Here a millisecond stands for a million instructions.
    perf::spawn_lines([](const char* line) { std::fprintf(stderr, "%s\n", line); });
    uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](const auto& value) {
        uint32_t words[sizeof value / 4];
        static_assert(sizeof words == sizeof value);
        std::memcpy(words, &value, sizeof value);
        for (auto word : words) {
            hash = (hash ^ word) * 1099511628211ull;
            hash ^= hash >> 29;
        }
    };
    for (auto* actor : w.actors()) {
        if (!actor || !actor->props) continue;
        mix(w.get_vec(actor, "Location"));
        mix(w.get_rot(actor, "Rotation"));
        mix(w.get_vec(actor, "Velocity"));
        mix(uint32_t(w.get_byte(actor, "Physics")));
    }
    const auto& p = impl->phases;
    if (!impl->pending.empty() && p.ns[perf::RootCollision] >= impl->over) {
        ++impl->slow;
        for (const auto& [stack, sum] : impl->pending) {
            auto& row = impl->queries[stack];
            row.first += sum.first;
            row.second += sum.second;
        }
    }
    impl->pending.clear();
    const auto u = [](uint64_t v) { return static_cast<unsigned long long>(v); };
    std::fprintf(impl->out.get(), "%d\t%d\t%s\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%u\t%llu\t%zu\t%016llx\n",
                 frame, zone, checkpoint.c_str(), u(cost), u(p.ns[perf::RootWorld]), u(p.ns[perf::RootScript]),
                 u(p.ns[perf::RootAnimTree]), u(p.ns[perf::RootCollision]), u(p.ns[perf::RootKismet]),
                 p.calls[perf::RootCollision], u(w.vm().stats().steps), w.actors().size(), u(hash));
}

void RouteCost::capture(const std::function<void(const std::function<void(int)>&)>& run, int frame, const std::string& checkpoint) {
    if (!impl) return;
    if (!impl->parts) {
        impl->parts.reset(std::fopen((impl->table + ".snapshot.tsv").c_str(), "w"));
        std::fputs("frame\tcheckpoint", impl->parts.get());
        for (const char* what : {"", ".lines", ".l1", ".l2"})
            for (const char* part : cache_model::kParts) std::fprintf(impl->parts.get(), "\t%s%s", part, what);
        std::fputc('\n', impl->parts.get());
    }
    constexpr int kCount = 6;
    uint64_t cost[kCount]{};
    cache_model::Count before[kCount];
    for (int i = 0; i < kCount; ++i) before[i] = cache_model::part_total(i);
    const bool cached = impl->cache.has(frame);
    int open = -1;
    uint64_t start = 0;
    const auto enter = [&](int part) {
        cache_model::end();
        impl->inside = false;
        const uint64_t now = instructions();
        if (open >= 0) cost[open] += now - start;
        open = part;
        if (cached && part >= 0) cache_model::part(part);
        start = instructions();
        impl->inside = part >= 0 && part == impl->sample_part && impl->samples.has(frame);
    };
    run(enter);
    enter(-1);
    auto* out = impl->parts.get();
    std::fprintf(out, "%d\t%s", frame, checkpoint.c_str());
    for (uint64_t c : cost) std::fprintf(out, "\t%llu", static_cast<unsigned long long>(c));
    for (auto field : {&cache_model::Count::lines, &cache_model::Count::l1, &cache_model::Count::l2})
        for (int i = 0; i < kCount; ++i)
            std::fprintf(out, "\t%llu", static_cast<unsigned long long>(cache_model::part_total(i).*field - before[i].*field));
    std::fputc('\n', out);
}
#else
struct RouteCost::Impl {};
void RouteCost::capture(const std::function<void(const std::function<void(int)>&)>&, int, const std::string&) {}
RouteCost::RouteCost(const std::string&) {
    if (std::getenv("ME_ROUTE_COST")) throw std::runtime_error("ME_ROUTE_COST needs an Apple Silicon host");
}
RouteCost::~RouteCost() = default;
void RouteCost::prepare(World&) {}
void RouteCost::begin(int) {}
void RouteCost::end(World&, int, int, const std::string&) {}
#endif
