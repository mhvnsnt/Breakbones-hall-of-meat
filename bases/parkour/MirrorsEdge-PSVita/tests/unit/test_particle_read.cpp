#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/particle_program.h"
#include "test.h"

using namespace amr;
using namespace amr::particles;

namespace {

// Every field of a program, one after the other.
struct Out {
    std::string b;
    void s(const std::string& v) { n(v.size()); b += v; }
    void n(uint64_t v) { b.append(reinterpret_cast<const char*>(&v), 8); }
    void f(float v) { b.append(reinterpret_cast<const char*>(&v), 4); }
    void v(const Vec3& a) { f(a.x), f(a.y), f(a.z); }
    void name(Name a) { s(NameTable::lower(names().str(a))); }  // the number of a name depends on what was loaded
    void d(const Distribution& a) {
        n(unsigned(a.source)); n(a.vector); n(a.lookup.size()); for (float x : a.lookup) f(x);
        n(a.op), n(a.chunk), n(a.type), f(a.time_scale), f(a.start_time), v(a.a), v(a.b);
        for (auto& c : a.curve) { n(c.size()); for (auto& p : c) f(p.in), f(p.out), f(p.arrive), f(p.leave), n(p.mode); }
        name(a.parameter), s(a.parameter_key), n(a.parameter_mode), f(a.input_min), f(a.input_max), f(a.output_min),
            f(a.output_max), n(a.visual_table);
    }
    void m(const Module& a) {
        n(unsigned(a.kind)), d(a.value), d(a.extra), d(a.third), name(a.source), n(a.flag1), n(a.flag2), n(a.flag3), n(a.mode),
            n(a.axes), f(a.scale);
        n(a.seeded), n(a.reset_seed), n(a.seed_from_instance), n(a.seed_is_index), n(a.random_seed), name(a.seed_parameter);
        n(a.seeds.size()); for (int x : a.seeds) n(uint32_t(x));
        n(!!a.visual);
        if (a.visual) { auto& x = *a.visual; s(x.source_key), s(x.seed_key), d(x.cylinder_velocity);
            for (auto o : x.orbit_options) n(o);
            n(x.dynamic.size()); for (auto& y : x.dynamic) d(y.value), n(y.method), n(y.emitter_time), n(y.spawn_only),
                n(y.scale_velocity); }
        n(!!a.collision);
        if (a.collision) { auto& x = *a.collision; n(x.rules.when_used_up), n(x.rules.pawns_are_free), n(x.rules.only_vertical),
            f(x.rules.dir_scalar), f(x.rules.vertical_fudge);
            d(x.damping), d(x.damping_rotation), d(x.max), d(x.delay), d(x.mass), n(x.push), n(x.drop_detail), n(x.sound),
                n(x.sound_kind), s(x.default_material); }
    }
    void l(const Lod& a) {
        for (bool x : {a.enabled, a.legacy, a.local, a.duration_range, a.delay_range, a.delay_first, a.recalc,
            a.kill_on_deactivate, a.kill_on_completed, a.mesh, a.anim_trail, a.has_spawn, a.collides}) n(x);
        f(a.duration), f(a.duration_low), f(a.delay), f(a.delay_low), n(uint32_t(a.loops)), d(a.rate), d(a.rate_scale);
        n(a.bursts.size()); for (auto& x : a.bursts) f(x.time), n(uint32_t(x.count)), n(uint32_t(x.low));
        n(a.modules.size()); for (auto& x : a.modules) m(x);
        auto& t = a.trail; n(t.render_as_blade), n(t.use_min_particle_distance), n(t.loop_spawn);
            for (auto& p : t.local_base_points) for (float x : p) f(x);
        f(t.min_particle_distance), f(t.min_tessellation_distance), n(t.max_trails), n(t.max_particles_per_trail);
        n(!!a.visual);
        if (a.visual) { auto& x = *a.visual; n(x.sprite), n(x.subuv), n(x.alignment), n(x.render_mode), n(x.lock_axis),
            n(x.columns), n(x.rows), n(uint32_t(x.random_changes));
            s(x.material.key), s(x.material.texture), n(unsigned(x.material.blend)), n(x.material.distortion),
                n(x.mesh_triangles.size()); }
    }
    void p(const Program& a) {
        s(a.path), n(unsigned(a.completion)), s(a.diagnostic), f(a.deadline), f(a.warmup), f(a.warmup_rate), f(a.delay),
            f(a.delay_low), n(a.delay_range), n(a.lod_method), n(a.update_mode), f(a.lod_interval), f(a.update_delta);
        n(a.distances.size()); for (float x : a.distances) f(x);
        n(a.slots.size()); for (auto& x : a.slots) { name(x.name), s(x.visual_name), n(x.present), n(x.lods.size());
            for (auto& y : x.lods) l(y); }
        n(!!a.visual); n(!!a.visual_image), n(a.visual_id);
        if (a.visual) p(*a.visual);
    }
};

uint64_t hash_of(const std::string& bytes, uint64_t hash = 14695981039346656037ull) {
    for (const char c : bytes) hash = (hash ^ uint8_t(c)) * 1099511628211ull;
    return hash;
}

}  // namespace

// Every effect of the first two chapters, both programs from one reading: the same as two readings, and the same as the reader
// that looked up every field by name. The number below was its result until 25 December; what the PC reads beyond it since then is
// named field by field in docs/engine/perf-particle-read-once.md.
TEST(me_effects_of_the_first_chapters_read_once_are_the_same) {
    const char* root = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!root) {
        amrtest::skip("set ME_MATERIAL_CAMPAIGN_PLAIN to the unpacked packages of the campaign");
        return;
    }
    std::vector<std::string> files{"Core", "Engine", "GameFramework", "Tp", "Ts", "TdGame", "TdSharedContent", "TdSpContent"}, levels;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        const auto name = entry.path().stem().string();
        for (const char* chapter : {"Tutorial_", "Edge_", "Escape_"})
            if (entry.path().extension() == ".upk" && name.rfind(chapter, 0) == 0) levels.push_back(name);
    }
    std::sort(levels.begin(), levels.end());
    files.insert(files.end(), levels.begin(), levels.end());
    Linker linker;
    std::string error;
    for (const auto& name : files) {
        auto package = Package::load_file(std::string(root) + "/" + name + ".upk", Package::Mode::kStream, &error);
        if (!package) throw std::runtime_error(name + ": " + error);
        linker.add_package(std::move(package));
    }
    CHECK(linker.link());
    instantiate_all(linker, nullptr);
    std::vector<std::pair<std::string, uint64_t>> effects;
    int other = 0;
    for (const Object* o : linker.objects()) {
        if (!o || !o->cls || !o->props || o->cls->path() != "Engine.ParticleSystem") continue;
        auto once = decode_with_visual(o);
        Out both, apart;
        both.p(once);
        auto twice = decode(o);
        twice.visual = std::make_shared<const Program>(decode(o, true));
        apart.p(twice);
        if (both.b != apart.b && other++ < 5) std::printf("    differs: %s\n", o->path().c_str());
        effects.emplace_back(o->path(), hash_of(both.b));
    }
    std::sort(effects.begin(), effects.end());
    uint64_t all = 14695981039346656037ull;
    for (const auto& [path, hash] : effects) all = hash_of(path + std::to_string(hash), all);
    std::printf("    %zu effects, %016llx\n", effects.size(), static_cast<unsigned long long>(all));
    CHECK_EQ(other, 0);
    CHECK_EQ(all, 0xe6d3144ad5a7939dull);
}
