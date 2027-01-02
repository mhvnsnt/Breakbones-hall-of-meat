// Host-only differential witness. Link with the same defines as amr_core.
// DATA TABLE CHAPTER STAGE OUTPUT. Use "-" for timing without hashing.
// Use writable private copies of the zone directories (identity receipts).
#include "core/actor_collision.h"
#include "core/me_sp01.h"
#include "host/world_state_hash.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <new>
#include <stdexcept>

using namespace amr;
namespace {
thread_local bool counting;
thread_local unsigned long long allocations;
}
#ifdef ME_COUNT_HEAP
// GNU ld --wrap=malloc,--wrap=calloc,--wrap=realloc. Only the calling thread.
extern "C" void* __real_malloc(size_t);
extern "C" void* __real_calloc(size_t, size_t);
extern "C" void* __real_realloc(void*, size_t);
extern "C" void* __wrap_malloc(size_t n) { allocations += counting; return __real_malloc(n); }
extern "C" void* __wrap_calloc(size_t n, size_t s) { allocations += counting; return __real_calloc(n,s); }
extern "C" void* __wrap_realloc(void* p, size_t n) { allocations += counting; return __real_realloc(p,n); }
void* operator new(size_t n) {
    if (void* p = __wrap_malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }
#endif

namespace {
void record(WorldStateHash& h, const CollisionHit& c) {
    h.scalar(c.hit); h.scalar(c.time); h.scalar(c.location); h.scalar(c.normal);
    h.object(c.actor); h.object(c.component); h.scalar(c.source); h.scalar(c.triangle);
    h.scalar(c.depth); h.scalar(c.mesh_triangle); h.scalar(c.place);
    h.scalar(bool(c.materials));
    if (c.materials) {
        h.scalar(c.materials->mesh); h.scalar(c.materials->body); h.scalar(c.materials->count);
        for (uint32_t i = 0; i < c.materials->count; ++i) h.scalar(c.materials->list()[i]);
    }
    h.scalar(c.section); h.object(c.material_interface); h.object(c.producer_phys_material);
    h.scalar(c.item); h.scalar(c.level_index); h.name(c.bone_name);
    h.scalar(c.start_penetrating); h.scalar(c.component_time);
}

using Clock = std::chrono::steady_clock;
struct Samples {
    std::vector<long long> ns;
    unsigned long long calls = 0;
    template<class F> void measure(F fn) {
        allocations = 0;
        const auto start = Clock::now();
        counting = true;
        fn();
        counting = false;
        const auto end = Clock::now();
        calls += allocations;
        ns.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(end-start).count());
    }
    void report(const char* label) {
        std::sort(ns.begin(), ns.end());
        const auto p = [&](size_t q) { return ns.at((ns.size()*q+99)/100-1); };
        std::printf("%s %u %lld %lld %lld ",label,unsigned(ns.size()),p(50),p(95),p(99));
#ifdef ME_COUNT_HEAP
        std::printf("%llu\n",calls);
#else
        std::puts("unmeasured");
#endif
    }
};
}

int main(int argc, char** argv) try {
    if (argc != 6 || std::getenv("AMR_STATE_HASH_SKIP_PARTICLES") || std::getenv("AMR_STATE_HASH_SKIP_SCENES"))
        throw std::runtime_error("expected DATA TABLE CHAPTER STAGE OUTPUT and full world hashes");
    std::ifstream table(argv[2]);
    if (!table) throw std::runtime_error("chapter table missing");
    campaign::add_chapters(table);
    const auto* chapter = campaign::chapter_for_id(argv[3]);
    if (!chapter) throw std::runtime_error("chapter missing");
    const auto& levels = chapter->zones.at(0);
    const std::string root = argv[4];
    MeRuntime rt;
    sp01::boot(rt,argv[1],root+"/plain",levels,"INT");
    sp01::Session session(rt);
    session.prepare(levels,root);
    auto& w = session.scene.world;
    const bool timing = std::string(argv[5]) == "-";
    if (timing) w.configure_touch_broadphase(TouchBroadphaseMode::On);
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    std::string why;
    if (!session.advance_to_playable_start(why)) throw std::runtime_error(why);
    std::ofstream output;
    if (!timing) {
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.open(argv[5],std::ios::binary);
    }
    PadSample pad{};
    pad.ly = 0;
    const auto first = w.frame();
    Samples ticks, trees;
    unsigned hits = 0, contacts = 0;
    std::vector<CollisionHit> list;
    list.reserve(64);
    for (int tick = 0; tick < 120; ++tick) {
        bool ok;
        ticks.measure([&] { ok = session.tick(pad); });
        if (!ok || session.world_held() || w.frame() != first+tick+1 || !w.script_errors().empty() ||
            !w.event_errors().empty() || !rt.vm->missing_natives().empty())
            throw std::runtime_error("failed or discontinuous tick " + std::to_string(tick));
        auto* pawn = w.get_object(w.local_player()->controller(),"Pawn");
        if (!pawn) throw std::runtime_error("no pawn");
        const auto p = w.get_vec(pawn,"Location");
        WorldStateHash log;
        if (!timing) {
            WorldStateHash state;
            log.scalar(state.world(w));
        }
        constexpr uint32_t seeds[]{0xe2a51c79,0x68bb5ed1,0x91de37a4};
        uint32_t seed = seeds[tick%3] ^ uint32_t(tick);
        auto draw = [&] { seed = seed*1664525u+1013904223u; return float(int(seed>>8)-8388608)/16384.f; };
        for (int i=0; i<128; ++i) {
            const Vec3 end{p.x+draw(),p.y+draw(),p.z+draw()};
            const Vec3 extent = i%2 ? Vec3{30,30,90} : Vec3{};
            LineTraceQuery q;
            q.part = LineTraceQuery::Part::Bsp;
            q.past_end = true;
            auto& level = session.scene.collision;
            CollisionHit hit;
            trees.measure([&] { hit = level.trace(p,end,extent,nullptr,-2,false,SweepContact::Any,nullptr,&q); });
            hits += hit.hit;
            if (timing) continue;
            record(log,hit);
            list.clear();
            q.part = LineTraceQuery::Part::All;
            q.hits = &list;
            record(log,level.trace(p,end,extent,nullptr,-2,false,SweepContact::Any,nullptr,&q));
            log.scalar(uint32_t(list.size()));
            for (const auto& c : list) record(log,c);
            contacts += unsigned(list.size());
            if (i%8) continue;
            CollisionHit actor,point;
            log.scalar(actor_blocking_sweep(w,pawn,p,i ? end : p,30,90,&actor,true));
            record(log,actor);
            log.scalar(level.point_check(end,{30,30,90},&point));
            record(log,point);
        }
        if (!timing) {
            const auto digest = log.hash.digest();
            output.write(reinterpret_cast<const char*>(&digest),sizeof digest);
        }
    }
    if (!timing) output.close();
    ticks.report("ticks");
    trees.report("bsp");
    std::printf("hits %u contacts %u\n",hits,contacts);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
