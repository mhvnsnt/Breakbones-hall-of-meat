// Standalone host bench. Link against amr_core. See perf-vm-script-dispatch.md.
#include "core/me_sp01.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>

using namespace amr;

namespace {
thread_local size_t allocations = 0;
}

// With --wrap, operator new goes through the same counter as direct heap calls.
#ifdef VM_WRAP_HEAP
extern "C" {
void* __real_malloc(size_t);
void* __real_calloc(size_t, size_t);
void* __real_realloc(void*, size_t);
void* __wrap_malloc(size_t n) { ++allocations; return __real_malloc(n); }
void* __wrap_calloc(size_t n, size_t size) { ++allocations; return __real_calloc(n, size); }
void* __wrap_realloc(void* p, size_t n) { ++allocations; return __real_realloc(p, n); }
}
#endif

void* operator new(size_t n) {
#ifndef VM_WRAP_HEAP
    ++allocations;
#endif
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

int main() try {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) throw std::runtime_error("Set ME_SP01_DATA and ME_SP01_STAGE");
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    core_start_random(12345);
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    auto& w = session.scene.world;
    if (!session.start().pawn) throw std::runtime_error("No pawn");
    std::string error;
    if (!session.advance_to_playable_start(error)) throw std::runtime_error(error);

    PadSample pad;
    pad.dt = 1.f / 60;
    const auto start = rt.vm->stats();
    using Clock = std::chrono::steady_clock;
    for (int i = 0; i < 180; ++i) {
        pad.ly = i >= 30 && i < 100 ? 64 : 128;
        allocations = 0;
        const auto t = Clock::now();
        if (!session.tick(pad)) throw std::runtime_error("Tick failed");
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t);
        const auto alloc = allocations;
        const auto s = rt.vm->stats();
        auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
        if (!pawn) throw std::runtime_error("Lost pawn");
        const auto position = w.get_vec(pawn, "Location");
        const auto velocity = w.get_vec(pawn, "Velocity");
        unsigned bits[6];
        static_assert(sizeof(position) == 3 * sizeof(unsigned));
        std::memcpy(bits, &position, sizeof(position));
        std::memcpy(bits + 3, &velocity, sizeof(velocity));
        // Compare columns 4 onward as text across runs, without timing or addresses.
        std::printf("tick %d %lld %llu %llu %llu %llu %08x %08x %08x %08x %08x %08x\n",
                    i, (long long)elapsed.count(), (unsigned long long)alloc,
                    (unsigned long long)(s.steps - start.steps), (unsigned long long)(s.calls - start.calls),
                    (unsigned long long)(s.native_calls - start.native_calls),
                    bits[0], bits[1], bits[2], bits[3], bits[4], bits[5]);
    }
    std::printf("errors %u missing %u\n", unsigned(w.event_errors().size()), unsigned(rt.vm->missing_natives().size()));
    return !w.event_errors().empty() || !rt.vm->missing_natives().empty();
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
} catch (const VmError& e) {
    std::fprintf(stderr, "%s\n", e.message.c_str());
    return 1;
}
