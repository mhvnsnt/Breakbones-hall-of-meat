// Differential host witness. Link against amr_core at each revision and compare
// the two binary outputs byte for byte. Run with DATA SP01_STAGE OUTPUT.
// Pass "-" for timing only (no file, world hashing or serialization).
#include "core/collision_instanced.h"
#include "core/me_sp01.h"
#include "host/world_state_hash.h"

#include <chrono>
#include <limits>
#include <cstdio>
#include <stdexcept>

using namespace amr;
namespace {
struct Witness {
    FILE* out;
    template<class T> void put(const T& value) {
        if (std::fwrite(&value, sizeof value, 1, out) != 1) throw std::runtime_error("short write");
    }
    void object(const Object* o) {
        put(bool(o));
        if (!o) return;
        put(o->id);
        if (!o->id) {
            const auto path = o->path();
            put(uint32_t(path.size()));
            for (char c : path) put(c);
        }
    }
    void hit(const CollisionHit& h) {
        put(h.hit); put(h.time); put(h.location); put(h.normal);
        object(h.actor); object(h.component);
        put(h.source); put(h.triangle); put(h.depth); put(h.mesh_triangle); put(h.place);
        put(bool(h.materials));
        if (h.materials) {
            put(h.materials->mesh); put(h.materials->body); put(h.materials->count);
            for (uint32_t i = 0; i < h.materials->count; ++i) put(h.materials->list()[i]);
        }
        put(h.section); object(h.material_interface); object(h.producer_phys_material);
        put(h.item); put(h.level_index); put(h.bone_name.index); put(h.bone_name.number);
        put(h.start_penetrating); put(h.component_time);
    }
    void trace(const CollisionHit& h, const LineTraceQuery* q) {
        if (!out) return;
        hit(h);
        put(uint32_t(q && q->hits ? q->hits->size() : 0));
        if (q && q->hits) for (const auto& other : *q->hits) hit(other);
    }
};

struct Random {
    uint32_t state;
    float offset(float span) {
        state = state * 1664525u + 1013904223u;
        return float(int32_t(state >> 8) - 8388608) * (span / 8388608.f);
    }
};
// Exact tangencies and empty/inverted extents, including aliased endpoints.
// Keep exceptional inputs off the clock and outside the live session.
void boundaries(Witness& log) {
    CollisionGeometry box;
    box.add_box({}, {4, 8, 16});
    box.finalize();
    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float tiny = std::numeric_limits<float>::denorm_min();
    for (float x : {0.f, -0.f, tiny, -tiny, 4.f, 5.f, std::nextafter(5.f, 0.f),
                    std::nextafter(5.f, infinity), infinity, -infinity, nan,
                    std::numeric_limits<float>::signaling_NaN()}) {
        for (float dx : {0.f, -0.f, 1.e-12f, std::nextafter(1.e-12f, 0.f), -1.e-12f, 2.f, -2.f}) {
            for (auto extent : {Vec3{}, Vec3{1, 1, 1}, Vec3{-1, -1, -1}}) {
                for (auto mode : {SweepContact::Any, SweepContact::Blocking, SweepContact::Clearance}) {
                    const Vec3 from{x, 0, 40}, to{x + dx, 0, -40};
                    log.trace(box.line_trace(from, to, extent, nullptr, -2, false, mode), nullptr);
                    log.trace(box.line_trace(from, from, extent, nullptr, -2, false, mode), nullptr);
                }
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc != 4 || std::getenv("AMR_STATE_HASH_SKIP_PARTICLES") || std::getenv("AMR_STATE_HASH_SKIP_SCENES"))
        throw std::runtime_error("expected DATA SP01_STAGE OUTPUT and full world hashes");
    const std::string root = argv[2];
    MeRuntime runtime;
    const auto& levels = campaign::chapter_for_id("SP01a")->zones.at(0);
    sp01::boot(runtime, argv[1], root + "/plain", levels, "INT");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    std::string why;
    if (!session.advance_to_playable_start(why)) throw std::runtime_error(why);
    auto& w = session.scene.world;
    auto& level = session.scene.collision;
    const bool timing = std::string(argv[3]) == "-";
    Witness log{timing ? nullptr : std::fopen(argv[3], "wb")};
    if (!timing && !log.out) throw std::runtime_error("cannot open witness");

    if (!timing) boundaries(log);
    PadSample pad{};
    pad.ly = 0;
    std::vector<CollisionHit> contacts;
    contacts.reserve(128);
    unsigned hits = 0, multi = 0, queries = 0;
    const auto first = w.frame();
    WorldStateHash route;
    for (unsigned tick = 0; tick < 120; ++tick) {
        if (!session.tick(pad) || session.world_held() || !w.script_errors().empty() || w.frame() != first + tick + 1)
            throw std::runtime_error("failed or discontinuous tick");
        auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
        if (!pawn) throw std::runtime_error("no pawn");
        const auto p = w.get_vec(pawn, "Location");
        if (!timing) {
            WorldStateHash snapshot;
            const auto value = snapshot.world(w);
            log.put(value);
            route.scalar(value);
        }
        constexpr uint32_t seeds[]{0xa68cdb17u, 0x7d1e349bu, 0xe875025du};
        Random random{seeds[tick % 3] ^ tick};
        for (unsigned i = 0; i < 1024; ++i) {
            const Vec3 from{p.x + random.offset(150), p.y + random.offset(150), p.z + random.offset(90)};
            const float span = i % 5 ? 80.f : 900.f;
            Vec3 to{from.x + random.offset(span), from.y + random.offset(span), from.z + random.offset(span)};
            if (i % 7 == 0) to = {from.x, from.y, from.z - 180};
            const Vec3 extent = i % 3 ? Vec3{30, 30, 90} : Vec3{};
            contacts.clear();
            LineTraceQuery q;
            q.complex = i % 11 == 0;
            q.material = i % 13 == 0;
            if (i % 19 == 0) q.hits = &contacts;
            const auto mode = SweepContact((i / 3) % 3);
            // Alias both endpoints on stationary checks.
            const Vec3& end = i % 29 ? to : from;
            CollisionHit hit;
            const auto begin = std::chrono::steady_clock::now();
            if (i % 8 == 1) level.sweep_cylinder(from, end, 30, 90, &hit, nullptr, &q);
            else hit = level.trace(from, end, extent, nullptr, -2.f, i % 4 == 0, mode, nullptr, &q);
            if (timing) {
                const auto dt = std::chrono::steady_clock::now() - begin;
                std::printf("ns %lld\n", (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(dt).count());
            }
            log.trace(hit, &q);
            hits += hit.hit;
            multi += contacts.size() > 1;
            ++queries;
        }
    }
    if (log.out && std::fclose(log.out)) throw std::runtime_error("close failed");
    std::printf("queries=%u hits=%u multi=%u world=%016llx\n", queries, hits, multi, (unsigned long long)route.hash.digest());
    return hits && multi && queries == 122880 ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
