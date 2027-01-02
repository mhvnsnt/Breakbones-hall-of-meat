// Standalone host bench. Link with the same defines as amr_core and --wrap for
// malloc, calloc, realloc, _Znwm and _Znam. Counters exclude boot and hashing.
#include "core/me_sp01.h"
#include "core/skelmesh.h"
#include "host/world_state_hash.h"
#include <chrono>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

using namespace amr;
static thread_local bool running;
static thread_local unsigned allocations;
extern "C" {
void* __real_malloc(size_t);
void* __real_calloc(size_t, size_t);
void* __real_realloc(void*, size_t);
void* __real__Znwm(size_t);
void* __real__Znam(size_t);
void* __wrap_malloc(size_t n) { allocations += running; return __real_malloc(n); }
void* __wrap_calloc(size_t n, size_t m) { allocations += running; return __real_calloc(n, m); }
void* __wrap_realloc(void* p, size_t n) { allocations += running; return __real_realloc(p, n); }
void* __wrap__Znwm(size_t n) { allocations += running; return __real__Znwm(n); }
void* __wrap__Znam(size_t n) { allocations += running; return __real__Znam(n); }
}
#ifdef TRACE_TICK
// Trace only calls across translation units. Internal normalizations may
// inline, and must not also be charged as public calls.
static FILE *awake, *matrix, *xform, *quat, *results;
static void record(FILE* file, const void* p, size_t size) {
    if (running && size && std::fwrite(p, 1, size, file) != size)
        throw std::runtime_error("short trace write");
}
namespace amr {
void trace_slots(unsigned slot, unsigned size, const uint64_t* bits, unsigned words) {
    const unsigned header[] = {slot, size, words};
    record(awake, header, sizeof header);
    record(awake, bits, sizeof *bits * words);
}
}  // namespace amr
static_assert(sizeof(Quat) == 16 && sizeof(BoneXform) == 28 && sizeof(Mat4) == 64);
extern "C" {
Quat __real__ZN3amr14quat_normalizeERKNS_4QuatE(const Quat&);
Mat4 __real__ZN3amr15mat4_from_xformERKNS_9BoneXformE(const BoneXform&);
Mat4 __real__ZN3amr8mat4_mulERKNS_4Mat4ES2_(const Mat4&, const Mat4&);
Quat __wrap__ZN3amr14quat_normalizeERKNS_4QuatE(const Quat& q) {
    record(quat, &q, sizeof q);
    const auto r = __real__ZN3amr14quat_normalizeERKNS_4QuatE(q);
    record(results, &r, sizeof r);
    return r;
}
Mat4 __wrap__ZN3amr15mat4_from_xformERKNS_9BoneXformE(const BoneXform& x) {
    record(xform, &x, sizeof x);
    const auto r = __real__ZN3amr15mat4_from_xformERKNS_9BoneXformE(x);
    record(results, &r, sizeof r);
    return r;
}
Mat4 __wrap__ZN3amr8mat4_mulERKNS_4Mat4ES2_(const Mat4& a, const Mat4& b) {
    record(matrix, &a, sizeof a);
    record(matrix, &b, sizeof b);
    const auto r = __real__ZN3amr8mat4_mulERKNS_4Mat4ES2_(a, b);
    record(results, &r, sizeof r);
    return r;
}
}
#endif

int main(int argc, char** argv) try {
    if (argc != 4) return 2;
    const std::string root(argv[1]);
    std::ifstream table(root + "/chapter.tsv");
    if (table) campaign::add_chapters(table);
    const auto levels = campaign::read_chapter_levels(root + "/zone.levels");
    MeRuntime rt;
    sp01::boot(rt, root, root + "/plain", levels, "INT");
    sp01::Session session(rt);
    session.prepare(levels, root);
    auto& w = session.scene.world;
    const auto game = session.start();
    if (!game.pawn || !game.error.empty()) throw std::runtime_error("start " + game.error);
    std::fprintf(stderr, "%s actors %u\n", levels.front().c_str(), unsigned(w.actors().size()));
#ifdef TRACE_TICK
    awake = std::fopen((root + "/awake.bin").c_str(), "wb");
    matrix = std::fopen((root + "/matrix.bin").c_str(), "wb");
    xform = std::fopen((root + "/xform.bin").c_str(), "wb");
    quat = std::fopen((root + "/quat.bin").c_str(), "wb");
    results = std::fopen((root + "/results.bin").c_str(), "wb");
    if (!awake || !matrix || !xform || !quat || !results) return 3;
#endif
    using Clock = std::chrono::steady_clock;
    const int ticks = std::stoi(argv[2]);
    const bool parity = std::string(argv[3]) == "hash";
    PadSample pad;
    pad.dt = 1.f / 30;
    for (int i = 0; i < ticks; ++i) {
        const int frame = w.frame();
        allocations = 0;
        running = true;
        const auto start = Clock::now();
        const bool ok = session.tick(pad);
        const auto end = Clock::now();
        running = false;
        if (!ok || w.frame() != frame + 1) throw std::runtime_error("missing world tick");
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
        const auto hash = parity ? WorldStateHash{}.world(w) : 0;
        std::printf("%d %lld %u %016llx\n", w.frame(), (long long)ns, allocations, (unsigned long long)hash);
    }
#ifdef TRACE_TICK
    for (FILE* f : {awake, matrix, xform, quat, results})
        if (std::fclose(f)) return 3;
#endif
    for (auto& err : w.event_errors()) std::fprintf(stderr, "%s\n", err.first.c_str());
    for (auto& err : rt.vm->missing_natives()) std::fprintf(stderr, "missing %s\n", err.c_str());
    return !w.event_errors().empty() || !rt.vm->missing_natives().empty();
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
