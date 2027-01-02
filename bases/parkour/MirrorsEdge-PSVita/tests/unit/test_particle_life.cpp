// ARCH7 step 2: the authoritative particle lifecycle (src/core/particle_life.cpp).
//
// Lab vectors TV-0002 (exchange/tests/TV-0002.json) and TV-0022 /
// TV-0022-trail2 are transcribed below; the JSON is not read at test time.
// The remaining cases cover reentrant OnSystemFinished dispatch, pool overflow
// and recycling, KillHeight threshold equality, warm-up, LOD transitions and
// exactly-once completion. Templates are hand-built particles::Program values
// keyed by a ParticleSystem object, so each case states its own clock.
//
// The classes come from the user's unpacked packages (kDataDir). The rewind
// test also accepts the Mirror's Edge tutorial packages via ME_SIM_PERF_PACK.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/particle_life.h"
#include "core/particle_order.h"
#include "core/particle_program.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "pkg_builder.h"
#include "temp_dir.h"
#include "test.h"
#include "suite_fixture.h"
#include "test_package_dir.h"

using namespace amr;
using namespace amr::particles;

namespace {

const char* kDataDir = amrtest::package_data_dir();
constexpr float kDt = 1.f / 30.f;

bool data_available() {
    std::FILE* f = std::fopen((std::string(kDataDir) + "/Engine.upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

struct Fixture {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    bool ok = false;

    bool load(const std::string& dir, std::initializer_list<const char*> packages) {
        std::string error;
        for (const char* name : packages) {
            auto p = Package::load_file(dir + "/" + name + ".upk", &error);
            if (!p) return false;
            lk.add_package(std::move(p));
        }
        lk.link();
        instantiate_all(lk, &inst);
        vm = std::make_unique<Vm>(lk);
        vm->register_core_natives();
        world = std::make_unique<World>(lk, *vm);
        world->register_natives();
        register_engine_actor_natives(*vm, *world);
        world->enable_particle_life(ParticleLifeConfig{});
        register_particle_natives(*vm, *world);
        ok = world->particle_life() != nullptr;
        return ok;
    }
    ParticleLife& life() { return *world->particle_life(); }
    Object* make(const char* cls, const char* name) {
        Class* c = lk.find_class(cls);
        return c ? vm->new_object(c, nullptr, names().make(name)) : nullptr;
    }
    Object* psc(const char* name = "TestPSC") { return make("Engine.ParticleSystemComponent", name); }
    Object* system(const char* name = "TestSystem") { return make("Engine.ParticleSystem", name); }
    Object* actor(const char* cls = "Engine.Emitter") {
        std::string why;
        return world->spawn(lk.find_class(cls), nullptr, Name{}, {0, 0, 0}, {0, 0, 0}, nullptr, &why);
    }
};

Fixture* fixture() {
    auto& f = amrtest::suite_fixture<Fixture>();
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (data_available())
            f.load(kDataDir, {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"});
    }
    if (!f.ok) {
        amrtest::skip("%s is not present", kDataDir);
        return nullptr;
    }
    return &f;
}

bool flag(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    return p && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}
void set_flag(Object* o, const char* name, bool v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}
template<class T> T value(Object* o, const char* name) {
    T v{};
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
template<class T> void put(Object* o, const char* name, T v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) std::memcpy(o->props + p->offset, &v, sizeof v);
}
void set_delegate(Object* psc, Object* target, const char* function) {
    Property* p = psc->cls->find_prop(names().make("__OnSystemFinished__Delegate"));
    if (!p) return;
    ScriptDelegate d;
    d.object = target;
    d.function = names().make(function);
    std::memcpy(psc->props + p->offset, &d, sizeof d);
}

Distribution constant(float v) {
    Distribution d;
    d.source = Distribution::Source::Constant;
    d.a = {v, 0, 0};
    return d;
}
Distribution constant3(Vec3 v) {
    Distribution d;
    d.source = Distribution::Source::Constant;
    d.vector = true;
    d.a = v;
    return d;
}

// One emitter: `loops` loops of `duration` seconds, a burst of `burst` at
// t=0, no continuous rate and a fixed lifetime.
Lod lod(int loops, float duration, int burst, float lifetime, bool legacy = false) {
    Lod l;
    l.enabled = true;
    l.legacy = legacy;
    l.loops = loops;
    l.duration = duration;
    l.has_spawn = true;
    l.rate = constant(0);
    if (burst) l.bursts.push_back({0.f, burst, -1});
    Module m;
    m.kind = Kind::Lifetime;
    m.value = constant(lifetime);
    l.modules.push_back(m);
    return l;
}

Program program(std::vector<std::vector<Lod>> slots, apt::Completion completion = apt::Completion::LifetimeScalar) {
    Program p;
    p.path = "Test.Template";
    p.completion = completion;
    p.lod_method = 1;  // DirectSet: no provisional automatic LOD
    for (auto& lods : slots) {
        Slot s;
        s.present = !lods.empty();
        s.name = names().make("Slot" + std::to_string(p.slots.size()));
        s.lods = std::move(lods);
        p.slots.push_back(std::move(s));
    }
    return p;
}

// A component attached to a fresh Emitter actor, running `p`.
struct Running {
    Object* psc = nullptr;
    Object* owner = nullptr;
    Object* system = nullptr;
};
Running start(Fixture& f, Program p, const char* name, bool auto_activate = true) {
    Running r;
    r.system = f.system((std::string(name) + "_T").c_str());
    f.life().set_program(r.system, std::move(p));
    r.psc = f.psc(name);
    r.owner = f.actor();
    set_flag(r.psc, "bAutoActivate", auto_activate);
    f.life().attached(r.psc, r.owner);
    f.life().set_template(r.psc, r.system);
    return r;
}

int ticks_until_finished(Fixture& f, Object* psc, int limit) {
    const uint32_t before = f.life().finish_dispatches(psc);
    for (int i = 1; i <= limit; ++i) {
        f.life().tick(kDt);
        if (f.life().finish_dispatches(psc) != before) return i;
    }
    return -1;
}

}  // namespace

// --- TV-0002 -----------------------------------------------------------------

// The particle components of a level lie side by side in its file, and each can bring a template to read. A look at the
// clock after 16 objects lets all of them through at once, and one template alone is longer than a step may be.
TEST(particle_life_looks_at_the_clock_after_each_emitter) {
    amrtest::TempDir dir("amr-particles-XXXXXX");
    const std::string path = dir.path + "/Engine.upk";
    amrtest::PkgBuilder pkg;
    pkg.add_export(0, 0, 0, "ParticleSystemComponent");
    {
        const auto bytes = pkg.build();
        std::FILE* file = std::fopen(path.c_str(), "wb");
        CHECK(file && std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size());
        if (file) std::fclose(file);
    }
    Linker lk;
    std::string why;
    lk.add_package(Package::load_file(path, &why));
    CHECK(lk.link());
    Vm vm(lk);
    World world(lk, vm);
    ParticleLife life(world, vm);
    Class* type = lk.find_class("Engine.ParticleSystemComponent");
    CHECK(type);
    if (!type) return;
    Property link;
    link.name = names().make("Template");
    link.pk = PropKind::Object;
    link.elem_size = sizeof(Object*);
    type->own_props.push_back(&link);

    Property item, emitters;
    item.pk = PropKind::Object;
    item.elem_size = sizeof(Object*);
    emitters.name = names().make("Emitters");
    emitters.pk = PropKind::Array;
    emitters.ref = &item;
    emitters.elem_size = sizeof(ScriptArray);
    Class plain, system;
    system.own_props.push_back(&emitters);
    Object* none[3]{};
    ScriptArray lists[3]{};  // the last template has three emitters
    lists[2].data = reinterpret_cast<uint8_t*>(none);
    lists[2].num = lists[2].max = 3;
    Object systems[3], objects[40];
    for (int i = 0; i < 3; ++i) {
        systems[i].cls = &system;
        systems[i].props = reinterpret_cast<uint8_t*>(&lists[i]);
    }
    Object* slots[40]{};
    std::vector<Object*> list;
    for (int i = 0; i < 40; ++i) {
        objects[i].cls = &plain;
        list.push_back(&objects[i]);
    }
    // Five side by side, two of them with a template that is known by then.
    const int used[] = {0, 1, 0, 2, 1};
    for (int i = 0; i < 5; ++i) {
        slots[20 + i] = &systems[used[i]];
        objects[20 + i].cls = type;
        objects[20 + i].props = reinterpret_cast<uint8_t*>(&slots[20 + i]);
    }
    size_t cursor = 0, known = 0, most = 0;
    std::vector<size_t> stops;
    const auto over = [&] {
        most = std::max(most, life.templates() - known);
        known = life.templates();
        stops.push_back(cursor);
        return true;
    };
    while (!life.prepare(list, cursor, over) && stops.size() < 40) {}
    CHECK_EQ(life.templates(), size_t(3));
    CHECK_EQ(most, size_t(1));
    CHECK((stops == std::vector<size_t>{16, 21, 22, 23, 23, 24, 32}));
    for (auto& o : objects) o.props = nullptr;
    for (auto& o : systems) o.props = nullptr;
    type->own_props.pop_back();
}

TEST(particle_life_tv0002_set_active) {
    Fixture* f = fixture();
    if (!f) return;
    struct V { const char* id; bool now, active, deactivated, completed; int call; };  // 1 activate, 2 deactivate
    const V vectors[] = {
        {"set-active-0-000", false, false, false, false, 0}, {"set-active-0-001", false, false, false, true, 0},
        {"set-active-0-010", false, false, true, false, 0},  {"set-active-0-011", false, false, true, true, 0},
        {"set-active-0-100", false, true, false, false, 2},  {"set-active-0-101", false, true, false, true, 0},
        {"set-active-0-110", false, true, true, false, 0},   {"set-active-0-111", false, true, true, true, 0},
        {"set-active-1-000", true, false, false, false, 1},  {"set-active-1-001", true, false, false, true, 1},
        {"set-active-1-010", true, false, true, false, 1},   {"set-active-1-011", true, false, true, true, 1},
        {"set-active-1-100", true, true, false, false, 0},   {"set-active-1-101", true, true, false, true, 1},
        {"set-active-1-110", true, true, true, false, 1},    {"set-active-1-111", true, true, true, true, 1},
    };
    for (const V& v : vectors) {
        Object* psc = f->psc(v.id);
        set_flag(psc, "bIsActive", v.active);
        set_flag(psc, "bWasDeactivated", v.deactivated);
        set_flag(psc, "bWasCompleted", v.completed);
        set_flag(psc, "bSuppressSpawning", false);  // only DeactivateSystem sets it
        f->life().set_active(psc, v.now);
        const bool activated = f->life().generation(psc) == 1;
        const bool deactivated = flag(psc, "bSuppressSpawning");
        const int call = activated ? 1 : deactivated ? 2 : 0;
        if (call != v.call) std::printf("    vector %s: call %d expected %d\n", v.id, call, v.call);
        CHECK_EQ(call, v.call);
        if (activated) CHECK(!flag(psc, "bJustAttached"));  // SetActive never forwards it
    }
}

TEST(particle_life_tv0002_kill_fov_completion_params) {
    Fixture* f = fixture();
    if (!f) return;
    // kill-sparse: instances first, null, last.
    Running sparse = start(*f, program({{lod(1, 1, 1, 1)}, {}, {lod(1, 1, 1, 1)}}), "KillSparse");
    f->life().kill_forced(sparse.psc);
    CHECK(f->life().kill_calls(sparse.psc) == std::vector<size_t>({0, 2}));
    // kill-empty: no instances.
    Object* empty = f->psc("KillEmpty");
    f->life().kill_forced(empty);
    CHECK(f->life().kill_calls(empty).empty());

    // SetFOV: slots null, sprite, mesh.
    Lod mesh = lod(0, 1, 0, 1);
    mesh.mesh = true;
    for (float fov : {0.f, -0.f, 75.f, -30.f}) {
        Running r = start(*f, program({{}, {lod(0, 1, 0, 1)}, {mesh}}), "Fov");
        f->life().set_fov(r.psc, fov);
        const float stored = value<float>(r.psc, "FOV");
        CHECK(std::memcmp(&stored, &fov, 4) == 0 || !r.psc->cls->find_prop(names().make("FOV")));
        CHECK(!f->life().fov_marker(r.psc, 1));
        CHECK_EQ(f->life().fov_marker(r.psc, 2), fov != 0.f);
    }
    // TV-0022 fov-zero-preserves-mesh-markers: 35 then -0.
    Running keep = start(*f, program({{lod(0, 1, 0, 1)}, {mesh}}), "FovKeep");
    f->life().set_fov(keep.psc, 35.f);
    f->life().set_fov(keep.psc, -0.f);
    CHECK(f->life().fov_marker(keep.psc, 1));
    CHECK(!f->life().fov_marker(keep.psc, 0));

    // HasCompleted: replay state, empty and null-only instance arrays.
    Running replay = start(*f, program({{}}), "Replay");
    put<uint8_t>(replay.psc, "ReplayState", 1);
    CHECK(!f->life().has_completed(replay.psc));
    Object* none = f->psc("CompletedEmpty");
    CHECK(f->life().has_completed(none));
    Running nulls = start(*f, program({{}, {}}), "CompletedNulls");
    CHECK_EQ(f->life().instance_slots(nulls.psc), size_t(2));
    CHECK(f->life().has_completed(nulls.psc));

    // Parameters: first match by name and type, None is ignored, actor may be null.
    Object* p = f->psc("Params");
    const Name scale = names().make("Scale");
    const float two = 2.f, five = 5.f;
    const Vec3 x{1, 0, 0};
    f->life().set_parameter(p, scale, 1, &two);
    f->life().set_parameter(p, Name{}, 1, &five);  // param-none
    f->life().set_parameter(p, scale, 2, &x);       // param-different-type appends
    f->life().set_parameter(p, scale, 1, &five);    // first Float entry updated in place
    Object* nobody = nullptr;
    f->life().set_parameter(p, names().make("Target"), 4, &nobody);
    Property* ap = p->cls->find_prop(names().make("InstanceParameters"));
    CHECK(ap);
    if (ap) {
        const auto& arr = *reinterpret_cast<ScriptArray*>(p->props + ap->offset);
        CHECK_EQ(arr.num, 3);
        Parameters params{p};
        float out = 0;
        CHECK(params.scalar(scale, &out));
        CHECK_EQ(out, 5.f);
    }
}

TEST(particle_life_tv0002_lod_and_warmup) {
    Fixture* f = fixture();
    if (!f) return;
    CHECK_EQ(ParticleLife::clamp_lod(-4, 1, 3), 0);  // lod-low-clamp
    CHECK_EQ(ParticleLife::clamp_lod(2, 2, 3), 2);   // lod-high-clamp
    // lod-instance-fallback: emitter LOD counts 3, 1 and a null slot.
    Running r = start(*f, program({{lod(0, 1, 0, 1), lod(0, 1, 0, 1), lod(0, 1, 0, 1)},
                                   {lod(0, 1, 0, 1)}, {}}), "LodFallback");
    f->life().set_lod(r.psc, 2);
    CHECK_EQ(value<int32_t>(r.psc, "LODLevel"), 2);
    CHECK_EQ(f->life().instance_lod(r.psc, 0), 2);
    CHECK_EQ(f->life().instance_lod(r.psc, 1), 0);
    CHECK_EQ(f->life().instance_lod(r.psc, 2), -1);
    // lod-same-index-early-return: the instance walk is skipped.
    const uint64_t events = f->life().events();
    f->life().set_lod(r.psc, 2);
    CHECK_EQ(f->life().events(), events);

    // warmup-three-ticks: 0.09 s in float32 0.032 s steps.
    Program warm = program({{lod(0, 1, 0, 1)}});
    warm.warmup = 0.09f;
    Running w = start(*f, warm, "Warmup");
    const auto& steps = f->life().warmup_steps(w.psc);
    CHECK_EQ(steps.size(), size_t(3));
    for (float s : steps) CHECK_EQ(s, 0.032f);
    CHECK_EQ(value<float>(w.psc, "WarmupTime"), 0.f);
    CHECK(!flag(w.psc, "bWarmingUp"));
    CHECK(!flag(w.psc, "bSkipUpdateDynamicDataDuringTick"));
}

// --- TV-0022 -----------------------------------------------------------------

TEST(particle_life_tv0022_pool) {
    Fixture* f = fixture();
    if (!f) return;
    Object* system = f->system("PoolSystem");
    f->life().set_program(system, program({{lod(1, 1, 2, 5)}}));
    Object* model = f->psc("PoolModel");
    // pool-tail-candidate-first: free [A, B, null], 200 active of 200.
    Object* pool = f->make("Engine.EmitterPool", "Pool");
    CHECK(pool);
    if (!pool) return;
    put<Object*>(pool, "PSCTemplate", model);
    put<int32_t>(pool, "MaxActiveEffects", 200);
    Object* a = f->psc("A");
    Object* b = f->psc("B");
    auto store = [&](const char* list, std::vector<Object*> items) {
        Property* lp = pool->cls->find_prop(names().make(list));
        auto& arr = *reinterpret_cast<ScriptArray*>(pool->props + lp->offset);
        array_resize(arr, int32_t(items.size()), sizeof(Object*));
        if (!items.empty()) std::memcpy(arr.data, items.data(), items.size() * sizeof(Object*));
    };
    auto load = [&](const char* list) {
        Property* lp = pool->cls->find_prop(names().make(list));
        auto& arr = *reinterpret_cast<ScriptArray*>(pool->props + lp->offset);
        if (!arr.num) return std::vector<Object*>{};
        return std::vector<Object*>(static_cast<Object**>(arr.data), static_cast<Object**>(arr.data) + arr.num);
    };
    std::vector<Object*> active;
    for (int i = 0; i < 200; ++i) active.push_back(f->psc("Busy"));
    store("ActiveComponents", active);
    store("PoolComponents", {a, b, nullptr});
    CHECK(f->life().checkout(pool, system) == b);
    CHECK(load("PoolComponents") == std::vector<Object*>({a}));
    CHECK_EQ(load("ActiveComponents").size(), size_t(201));

    // pool-cap-recycles-oldest-when-no-free: active [Oldest, Newest], cap 2.
    Object* pool2 = f->make("Engine.EmitterPool", "Pool2");
    pool = pool2;
    put<Object*>(pool, "PSCTemplate", model);
    put<int32_t>(pool, "MaxActiveEffects", 2);
    Running oldest = start(*f, program({{lod(1, 1, 2, 5)}}), "Oldest");
    Running newest = start(*f, program({{lod(1, 1, 2, 5)}}), "Newest");
    f->life().set_template(oldest.psc, system);
    f->life().tick(kDt);
    CHECK(f->life().live_particles(oldest.psc) > 0);
    store("ActiveComponents", {oldest.psc, newest.psc});
    store("PoolComponents", {});
    Object* got = f->life().checkout(pool, system);
    CHECK(got == oldest.psc);
    CHECK_EQ(f->life().live_particles(oldest.psc), size_t(0));  // old particles force-killed
    CHECK(load("ActiveComponents") == std::vector<Object*>({newest.psc, oldest.psc}));

    // Overflow from an empty pool: construct until the cap, then recycle.
    Object* pool3 = f->make("Engine.EmitterPool", "Pool3");
    put<Object*>(pool3, "PSCTemplate", model);
    put<int32_t>(pool3, "MaxActiveEffects", 3);
    std::vector<Object*> got3;
    for (int i = 0; i < 5; ++i) got3.push_back(f->life().checkout(pool3, system));
    CHECK(got3[0] && got3[1] && got3[2]);
    CHECK(got3[3] == got3[0]);
    CHECK(got3[4] == got3[1]);
    pool = pool3;
    CHECK_EQ(load("ActiveComponents").size(), size_t(3));
    // Return path: the component goes to the free tail and is reused first.
    f->life().give_back(pool3, got3[2]);
    CHECK(load("PoolComponents") == std::vector<Object*>({got3[2]}));
    CHECK(f->life().checkout(pool3, system) == got3[2]);
    // Null or pending-kill returns are ignored.
    f->life().give_back(pool3, nullptr);
    CHECK(load("PoolComponents").empty());
}

TEST(particle_life_tv0022_lod_lighting_trail2) {
    Fixture* f = fixture();
    if (!f) return;
    const std::vector<float> thresholds{0, 100, 200};
    CHECK_EQ(ParticleLife::distance_lod(thresholds, 99), 0);
    CHECK_EQ(ParticleLife::distance_lod(thresholds, 100), 1);
    CHECK_EQ(ParticleLife::distance_lod(thresholds, 200), 2);
    CHECK_EQ(ParticleLife::distance_lod(thresholds, 180), 1);  // last valid view of [30, 180]
    // lod-pool-direct-set-wins: a DirectSet override never queries distance.
    Program auto_lod = program({{lod(0, 1, 0, 1), lod(0, 1, 0, 1)}});
    auto_lod.lod_method = 0;
    Running direct = start(*f, auto_lod, "DirectSet", false);
    set_flag(direct.psc, "bOverrideLODMethod", true);
    put<uint8_t>(direct.psc, "LODMethod", 1);
    f->life().activate(direct.psc, false);
    CHECK_EQ(value<int32_t>(direct.psc, "LODLevel"), 0);

    // breakable-lighting-copies-initialized-channels.
    Class* breakable_class = f->lk.find_class("AliceGame.GameBreakableActor");
    if (!breakable_class) breakable_class = f->lk.find_class("GameFramework.GameBreakableActor");
    if (breakable_class) {
        Object* breakable = f->vm->new_object(breakable_class, nullptr, names().make("Breakable"));
        Object* emitter = f->actor();
        Object* psc = f->psc("Lit");
        put<Object*>(emitter, "ParticleSystemComponent", psc);
        set_flag(breakable, "bParticlesAcceptLights", true);
        set_flag(breakable, "bParticlesAcceptDynamicLights", false);
        set_flag(psc, "bAcceptsLights", false);
        set_flag(psc, "bAcceptsDynamicLights", true);
        f->life().set_particles_lighting(breakable, emitter);
        CHECK(flag(psc, "bAcceptsLights"));
        CHECK(!flag(psc, "bAcceptsDynamicLights"));
    } else {
        std::printf("    note: GameBreakableActor class not found, lighting vector skipped\n");
    }

    // TV-0022-trail2 motion gate: strictly greater on either edge.
    CHECK(!ParticleLife::blade_motion(0, 0, 10));
    CHECK(!ParticleLife::blade_motion(10, 10, 10));
    CHECK(ParticleLife::blade_motion(0, 10.5f, 10));
    CHECK(ParticleLife::blade_motion(10.5f, 0, 10));
    // Thirty units: 4 pairs at a 10 unit interval, 1 / 3 / 1 for 30 / 12 / 0.
    CHECK_EQ(ParticleLife::blade_requests(30, 10), 4);
    CHECK_EQ(ParticleLife::blade_requests(30, 30), 1);
    CHECK_EQ(ParticleLife::blade_requests(30, 12), 3);
    CHECK_EQ(ParticleLife::blade_requests(30, 0), 1);
    // Overflow: cap 6, live 5, request 3; loop-spawn expires the tail.
    size_t removed = 0;
    CHECK_EQ(ParticleLife::blade_admit(5, 3, 6, false, &removed), size_t(0));
    CHECK_EQ(removed, size_t(0));
    CHECK_EQ(ParticleLife::blade_admit(5, 3, 6, true, &removed), size_t(3));
    CHECK_EQ(removed, size_t(3));
    // Exact capacity keeps the final slot: cap 6, live 4, request 2.
    CHECK_EQ(ParticleLife::blade_admit(4, 2, 6, false, &removed), size_t(1));
    CHECK_EQ(ParticleLife::blade_admit(4, 2, 6, true, &removed), size_t(1));
}

TEST(particle_life_rewind_emitter_instances) {
    // Exercise the same native stub as TdWeapon.HideShellEject when the
    // tutorial pack is available. The emitter clocks belong to Engine.
    Fixture me;
    Fixture* f = nullptr;
    if (const char* pack = std::getenv("ME_SIM_PERF_PACK")) {
        CHECK(me.load(std::string(pack) + "/plain", {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}));
        if (me.ok) f = &me;
    } else {
        f = fixture();
    }
    if (!f) return;
    auto& life = f->life();
    auto rewind = [&](Object* c) {
        CHECK(f->world->event_parms(c, "RewindEmitterInstances", {}, {}, true));
    };
    auto* empty = f->psc("EmptyRewind");
    rewind(empty);
    CHECK_EQ(life.instance_slots(empty), 0u);

    Lod burst = lod(1, 1.f, 0, 2.f);
    burst.bursts.push_back({.25f, 2, -1});
    Lod legacy = burst;
    legacy.legacy = true;
    auto* c = start(*f, program({{burst}, {}, {legacy}}), "Rewind").psc;
    life.tick(.25f);
    CHECK_EQ(life.live_particles(c), 4u);
    rewind(c);
    CHECK_EQ(life.instance_lod(c, 1), -1);
    CHECK_EQ(life.live_particles(c), 4u);
    life.tick(.125f);
    CHECK_EQ(life.live_particles(c), 4u);
    life.tick(.125f);
    CHECK_EQ(life.live_particles(c), 8u);
    life.deactivate(c);
    rewind(c);
    life.tick(.25f);
    CHECK(flag(c, "bWasDeactivated") && flag(c, "bSuppressSpawning"));
    CHECK_EQ(life.live_particles(c), 8u);
    CHECK_EQ(life.generation(c), 1u);
    CHECK_EQ(life.finish_dispatches(c), 0u);
}

// --- completion --------------------------------------------------------------

TEST(particle_life_completion_exactly_once) {
    Fixture* f = fixture();
    if (!f) return;
    // One loop of 1 s, a burst of 3 at t=0 living 0.5 s.
    Running r = start(*f, program({{lod(1, 1.f, 3, 0.5f)}}), "Once");
    CHECK_EQ(f->life().generation(r.psc), 1u);
    CHECK_EQ(f->life().live_particles(r.psc), size_t(0));
    f->life().tick(kDt);
    CHECK_EQ(f->life().live_particles(r.psc), size_t(3));
    const int at = ticks_until_finished(*f, r.psc, 120);
    // SecondsSinceCreation crosses 1.0 on the 30th tick in float32.
    float clock = 0;
    int expected = 0;
    while (clock < 1.f) { clock += kDt; ++expected; }
    CHECK_EQ(at + 1, expected);
    CHECK_EQ(f->life().finish_dispatches(r.psc), 1u);
    CHECK_EQ(f->life().finished_generation(r.psc), 1u);
    CHECK(!flag(r.psc, "bIsActive"));
    CHECK(flag(r.psc, "bWasDeactivated"));
    CHECK(flag(r.psc, "bWasCompleted"));
    for (int i = 0; i < 60; ++i) f->life().tick(kDt);
    CHECK_EQ(f->life().finish_dispatches(r.psc), 1u);
    // A new activation is a new generation and completes once more.
    f->life().activate(r.psc, false);
    CHECK_EQ(f->life().generation(r.psc), 2u);
    CHECK(ticks_until_finished(*f, r.psc, 120) > 0);
    CHECK_EQ(f->life().finish_dispatches(r.psc), 2u);
    CHECK_EQ(f->life().finished_generation(r.psc), 2u);

    // Infinite loops never complete until deactivated, then drain.
    Running loop = start(*f, program({{lod(0, 1.f, 2, 0.5f)}}, apt::Completion::NeverUnlessDeactivated), "Loop");
    CHECK_EQ(ticks_until_finished(*f, loop.psc, 90), -1);
    f->life().deactivate(loop.psc);
    const int drain = ticks_until_finished(*f, loop.psc, 60);
    CHECK(drain > 0 && drain <= 16);
}

TEST(particle_life_time_bound_matches_deadline) {
    Fixture* f = fixture();
    if (!f) return;
    Program p = program({{lod(1, 1.f, 1, 0.25f)}, {lod(1, 1.1f, 2, 0.5f)}}, apt::Completion::TimeBound);
    p.deadline = 1.1f;
    Running r = start(*f, p, "TimeBound");
    float clock = 0;
    int expected = 0;
    while (clock < 1.1f) { clock += kDt; ++expected; }
    CHECK_EQ(ticks_until_finished(*f, r.psc, 90), expected);
    // A wrong T_done fails loudly under strict mode.
    ParticleLife strict(*f->world, *f->vm, ParticleLifeConfig{0, true});
    Program bad = p;
    bad.deadline = 2.f;
    Object* system = f->system("BadDeadline");
    strict.set_program(system, bad);
    Object* psc = f->psc("Strict");
    set_flag(psc, "bAutoActivate", true);
    strict.attached(psc, f->actor());
    strict.set_template(psc, system);
    bool threw = false;
    try {
        for (int i = 0; i < 60; ++i) strict.tick(kDt);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(particle_life_unclassified_fails_loudly) {
    Fixture* f = fixture();
    if (!f) return;
    Program p = program({{lod(1, 1.f, 1, 0.25f)}}, apt::Completion::Unclassified);
    p.diagnostic = "slot 0 LOD 0: ParticleModuleSpawn.Rate";
    ParticleLife strict(*f->world, *f->vm, ParticleLifeConfig{0, true});
    Object* system = f->system("Unclassified");
    strict.set_program(system, p);
    Object* psc = f->psc("UnclassifiedPSC");
    set_flag(psc, "bAutoActivate", true);
    bool threw = false;
    try {
        strict.set_template(psc, system);
    } catch (const std::runtime_error& e) {
        threw = std::string(e.what()).find("UNCLASSIFIED") != std::string::npos;
    }
    CHECK(threw);
    // Runtime (non-strict) logs once and keeps going.
    f->life().set_program(system, p);
    Object* logged = f->psc("UnclassifiedLogged");
    set_flag(logged, "bAutoActivate", true);
    f->life().set_template(logged, system);
    CHECK_EQ(f->life().generation(logged), 1u);
}

// --- reentrant dispatch --------------------------------------------------------

namespace {
int g_hook_mode = 0;
Object* g_hook_owner = nullptr;
Object* g_hook_next = nullptr;
void hook_native(Vm& vm, Frame& fr, Object*, uint8_t*) {
    Object* psc = vm.get_object(fr);
    vm.finish(fr);
    ParticleLife* life = vm.world->particle_life();
    if (g_hook_mode == 1) vm.world->destroy(g_hook_owner);
    if (g_hook_mode == 2) life->activate(psc, false);
    if (g_hook_mode == 3) life->set_template(psc, g_hook_next);
}
}  // namespace

TEST(particle_life_reentrant_finish_destroy_reactivate) {
    Fixture* f = fixture();
    if (!f) return;
    // Emitter.OnParticleSystemFinished (script) with bDestroyOnSystemFinish.
    Running e = start(*f, program({{lod(1, 0.5f, 1, 0.2f)}}), "EmitterFinish");
    set_delegate(e.psc, e.owner, "OnParticleSystemFinished");
    set_flag(e.owner, "bDestroyOnSystemFinish", true);
    CHECK(ticks_until_finished(*f, e.psc, 60) > 0);
    CHECK_EQ(value<float>(e.owner, "LifeSpan"), 0.0001f);
    CHECK(!flag(e.owner, "bCurrentlyActive"));

    // EmitterPool.OnParticleSystemFinished (script): the pool takes the
    // component back from inside the dispatch.
    Object* pool = f->make("AliceGame.AliceGameEmitterPool", "FinishPool");
    if (!pool) pool = f->make("Engine.EmitterPool", "FinishPool");
    Object* pooled_system = f->system("PooledSystem");
    f->life().set_program(pooled_system, program({{lod(1, 0.5f, 1, 0.2f)}}));
    put<Object*>(pool, "PSCTemplate", f->psc("FinishPoolModel"));
    put<int32_t>(pool, "MaxActiveEffects", 4);
    Object* pooled = f->life().checkout(pool, pooled_system);
    CHECK(pooled);
    if (pooled) {
        f->life().attached(pooled, f->actor());
        set_delegate(pooled, pool, "OnParticleSystemFinished");
        CHECK(ticks_until_finished(*f, pooled, 60) > 0);
        Property* free_list = pool->cls->find_prop(names().make("PoolComponents"));
        const auto& arr = *reinterpret_cast<ScriptArray*>(pool->props + free_list->offset);
        CHECK_EQ(arr.num, 1);
        CHECK(arr.num == 1 && static_cast<Object**>(arr.data)[0] == pooled);
        CHECK(!flag(pooled, "bIsActive"));
    }

    // Callbacks that destroy the owner, reactivate the component or replace
    // its template. The pool's script OnParticleSystemFinished calls
    // ReturnToPool, which is bound to a test native here.
    CHECK(f->vm->register_native("Engine.EmitterPool.ReturnToPool", hook_native));
    Object* hook = pool;
    auto enlist = [&](Object* psc) {
        Property* lp = hook->cls->find_prop(names().make("ActiveComponents"));
        auto& arr = *reinterpret_cast<ScriptArray*>(hook->props + lp->offset);
        array_resize(arr, 1, sizeof(Object*));
        std::memcpy(arr.data, &psc, sizeof psc);
    };

    Running d = start(*f, program({{lod(1, 0.5f, 1, 0.2f)}}), "DestroyFinish");
    // A destroyable owner (placed Emitters are bNoDelete).
    if (Class* spawnable = f->lk.find_class("Engine.EmitterSpawnable")) {
        f->life().detached(d.psc);
        std::string why;
        d.owner = f->world->spawn(spawnable, nullptr, Name{}, {0, 0, 0}, {0, 0, 0}, nullptr, &why);
        f->life().attached(d.psc, d.owner);
    }
    g_hook_mode = 1;
    g_hook_owner = d.owner;
    enlist(d.psc);
    set_delegate(d.psc, hook, "OnParticleSystemFinished");
    CHECK(ticks_until_finished(*f, d.psc, 60) > 0);
    CHECK(!f->world->is_live(d.owner));
    f->life().activate(d.psc, false);
    for (int i = 0; i < 60; ++i) f->life().tick(kDt);
    CHECK_EQ(f->life().finish_dispatches(d.psc), 1u);  // detached: never ticks again

    // Reactivation inside the callback: the retail continuation still resets
    // and deactivates the component, so generation 2 never dispatches.
    Running a = start(*f, program({{lod(1, 0.5f, 1, 0.2f)}}), "ReactivateFinish");
    g_hook_mode = 2;
    enlist(a.psc);
    set_delegate(a.psc, hook, "OnParticleSystemFinished");
    CHECK(ticks_until_finished(*f, a.psc, 60) > 0);
    CHECK_EQ(f->life().generation(a.psc), 2u);
    CHECK_EQ(f->life().finished_generation(a.psc), 1u);
    CHECK(!flag(a.psc, "bIsActive"));
    CHECK(flag(a.psc, "bWasDeactivated"));
    CHECK(flag(a.psc, "bWasCompleted"));
    for (int i = 0; i < 60; ++i) f->life().tick(kDt);
    CHECK_EQ(f->life().finish_dispatches(a.psc), 1u);

    // Replacement inside the callback: the new template is kept, the
    // continuation deactivates it, and a later activation completes once on
    // the new clock.
    Running t = start(*f, program({{lod(1, 0.5f, 1, 0.2f)}}), "ReplaceFinish");
    g_hook_mode = 3;
    g_hook_next = f->system("ReplaceNext");
    f->life().set_program(g_hook_next, program({{lod(1, 2.f, 1, 0.2f)}}));
    enlist(t.psc);
    set_delegate(t.psc, hook, "OnParticleSystemFinished");
    CHECK(ticks_until_finished(*f, t.psc, 60) > 0);
    CHECK(value<Object*>(t.psc, "Template") == g_hook_next);
    CHECK(flag(t.psc, "bWasDeactivated"));
    g_hook_mode = 0;
    f->life().activate(t.psc, false);
    const int again = ticks_until_finished(*f, t.psc, 120);
    CHECK(again >= 59 && again <= 61);
    CHECK_EQ(f->life().finish_dispatches(t.psc), 2u);
    register_particle_natives(*f->vm, *f->world);  // restore ReturnToPool
    for (const auto& [k, n] : f->world->event_errors()) std::printf("    event error %s x%d\n", k.c_str(), n);
}

// --- KillHeight and LOD transitions -----------------------------------------------

TEST(particle_life_kill_height_threshold_equality) {
    Fixture* f = fixture();
    if (!f) return;
    CHECK(!ParticleLife::killed_by_height(100.f, 100.f, true));
    CHECK(!ParticleLife::killed_by_height(100.f, 100.f, false));
    CHECK(ParticleLife::killed_by_height(99.99f, 100.f, true));
    CHECK(ParticleLife::killed_by_height(100.01f, 100.f, false));
    for (float z : {100.f, 99.f}) {
        Lod l = lod(1, 1.f, 4, 0.9f);
        Module at;
        at.kind = Kind::Location;
        at.value = constant3({0, 0, z});
        l.modules.push_back(at);
        Module kill;
        kill.kind = Kind::KillHeight;
        kill.value = constant(100.f);
        kill.flag1 = true;  // bFloor
        kill.flag2 = true;  // bAbsolute
        l.modules.push_back(kill);
        Running r = start(*f, program({{l}}, apt::Completion::FullScalar),
                          z == 100.f ? "KillEqual" : "KillBelow");
        f->life().tick(kDt);
        CHECK_EQ(f->life().live_particles(r.psc), z == 100.f ? size_t(4) : size_t(0));
    }
}

TEST(particle_life_kill_box) {
    Fixture* f = fixture();
    if (!f) return;
    for (float z : {100.f, 99.f}) {
        Lod l = lod(1, 1.f, 4, 0.9f);
        Module at;
        at.kind = Kind::Location;
        at.value = constant3({0, 0, z});
        l.modules.push_back(at);
        Module kill;
        kill.kind = Kind::KillBox;
        kill.value = constant3({-1, -1, 50}), kill.extra = constant3({1, 1, 100});
        kill.flag1 = true;  // bKillInside
        kill.flag2 = true;  // bAbsolute
        l.modules.push_back(kill);
        CHECK(l.spatial());
        Running r = start(*f, program({{l}}, apt::Completion::FullScalar), z == 100.f ? "BoxSide" : "BoxInside");
        f->life().tick(kDt);
        CHECK_EQ(f->life().live_particles(r.psc), z == 100.f ? size_t(4) : size_t(0));
    }
}

TEST(particle_life_lod_transition) {
    Fixture* f = fixture();
    if (!f) return;
    // LOD 0 has a burst at 0.5 s and lives 0.2 s; LOD 1 is disabled.
    Lod high = lod(1, 2.f, 0, 0.2f);
    high.bursts.push_back({0.5f, 5, -1});
    Lod off = lod(1, 2.f, 0, 0.2f);
    off.enabled = false;
    Running r = start(*f, program({{high, off}}), "LodTransition");
    for (int i = 0; i < 18; ++i) f->life().tick(kDt);  // 0.6 s: burst fired
    CHECK_EQ(f->life().live_particles(r.psc), size_t(5));
    f->life().set_lod(r.psc, 1);  // disabled LOD kills the live particles
    CHECK_EQ(f->life().instance_lod(r.psc, 0), 1);
    CHECK_EQ(f->life().live_particles(r.psc), size_t(0));
    // Back on LOD 0, the burst time is already past: marked fired, no refire.
    f->life().set_lod(r.psc, 0);
    for (int i = 0; i < 3; ++i) f->life().tick(kDt);
    CHECK_EQ(f->life().live_particles(r.psc), size_t(0));
}

// --- retail templates (private data) --------------------------------------------
//
// AMR_PARTICLE_DATA_DIR: the unpacked retail packages (packages-all).
// AMR_PARTICLE_IMAGE_DIR: the matching W1 APT1 images (apt1-integ3/w1).
// AMR_PARTICLE_MANIFEST: the 68-template fight CSV (template path first column).
// Without them the case prints SKIP. With them it checks the cook's classes
// for the fight templates, runs every TIME_BOUND template uninterrupted at
// 30 Hz under the strict T_done cross-check, requires each UNCLASSIFIED
// template to fail loudly, and runs every template twice for identical
// lifecycle hashes.
#include <fstream>
#include <map>
#include <set>

#include "core/cache_hash.h"

TEST(particle_life_retail_templates) {
    const char* data = std::getenv("AMR_PARTICLE_DATA_DIR");
    const char* images = std::getenv("AMR_PARTICLE_IMAGE_DIR");
    const char* manifest = std::getenv("AMR_PARTICLE_MANIFEST");
    if (!data || !images || !manifest) {
        amrtest::skip("AMR_PARTICLE_DATA_DIR, AMR_PARTICLE_IMAGE_DIR or AMR_PARTICLE_MANIFEST unset");
        return;
    }
    Linker lk;
    std::string error;
    for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "Startup",
                             "AliceGame", "Chapter1_W1_Cin_121b", "Chapter1_W1_VoT_04", "Chapter1_W1_VoT_04_S",
                             "Chapter1_W1_VoT_05_NPC", "Chapter1_W1_VoT_05_S"}) {
        auto p = Package::load_file(std::string(data) + "/" + name + ".upk", &error);
        CHECK(p != nullptr);
        if (!p) { std::printf("    %s: %s\n", name, error.c_str()); return; }
        lk.add_package(std::move(p));
    }
    CHECK(lk.configure_particle_cook(images, &error));
    CHECK(lk.link());
    InstanceStats inst;
    instantiate_all(lk, &inst);
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    register_engine_actor_natives(vm, world);
    Class* emitter = lk.find_class("Engine.Emitter");
    Class* psc_class = lk.find_class("Engine.ParticleSystemComponent");

    // TV-0022-spawn-sources. Isolate a cooked LOD and hold its clock in the
    // initial loop so live counts measure requests under the vector gates.
    auto check_requests = [&](const char* path, size_t lod_index, float dt,
                              size_t first, size_t second) {
        ParticleLife life(world, vm, ParticleLifeConfig{0, true});
        Object* source = lk.find(path);
        CHECK(source);
        if (!source) return;
        const auto cooked = life.program(source);
        CHECK(!cooked->slots.empty() && cooked->slots[0].lods.size() > lod_index);
        if (cooked->slots.empty() || cooked->slots[0].lods.size() <= lod_index) return;
        Lod request_lod = cooked->slots[0].lods[lod_index];
        request_lod.delay = request_lod.delay_low = 0;
        request_lod.delay_range = false;
        request_lod.duration = request_lod.duration_low = 1;
        request_lod.duration_range = false;
        request_lod.loops = 1;
        request_lod.modules = lod(1, 1, 0, 1).modules;
        Object* system = vm.new_object(source->cls, nullptr, names().make("SpawnVectorTemplate"));
        life.set_program(system, program({{request_lod}}));

        std::string why;
        Object* owner = world.spawn(emitter, nullptr, Name{}, {0, 0, 0}, {0, 0, 0}, nullptr, &why);
        Object* psc = vm.new_object(psc_class, nullptr, names().make("SpawnVectorPSC"));
        set_flag(psc, "bAutoActivate", true);
        life.attached(psc, owner);
        life.set_template(psc, system);
        life.tick(dt);
        CHECK_EQ(life.live_particles(psc), first);
        life.tick(dt);
        CHECK_EQ(life.live_particles(psc), second);
        world.destroy(owner);
    };
    check_requests("FX_NPC_DoomGrunt.P_NPC_Grunt_SpawnBubbles", 0, .1f, 2, 4);
    check_requests("FX_NPC_DoomGrunt.P_NPC_Grunt_SpawnBubbles", 1, .1f, 1, 2);
    check_requests("BR_Tears.BR_TearsA.BR_TearsA_Break_P", 0, .02f, 2, 2);
    check_requests("FX_Wpn_VorpalBlade.Lv01.P_VB_BladeTrail_Lv01", 0, .1f, 0, 0);

    std::set<std::string> paths;
    std::ifstream in(manifest);
    std::string line;
    std::getline(in, line);
    while (std::getline(in, line)) paths.insert(line.substr(0, line.find(',')));
    std::map<apt::Completion, int> counts;
    int found = 0, time_bound_done = 0, unclassified_loud = 0, deterministic = 0;
    for (const std::string& path : paths) {
        Object* system = lk.find(path);
        if (!system) { std::printf("    missing %s\n", path.c_str()); continue; }
        ++found;
        uint64_t digests[2]{};
        for (int run = 0; run < 2; ++run) {
            ParticleLife life(world, vm, ParticleLifeConfig{0, true});
            const auto program = life.program(system);
            if (run == 0) ++counts[program->completion];
            std::string why;
            Object* owner = world.spawn(emitter, nullptr, Name{}, {0, 0, 0}, {0, 0, 0}, nullptr, &why);
            Object* psc = vm.new_object(psc_class, nullptr, names().make("RetailPSC"));
            set_flag(psc, "bAutoActivate", true);
            life.attached(psc, owner);
            bool threw = false;
            int finished_at = -1;
            try {
                life.set_template(psc, system);
                for (int i = 1; i <= 900 && finished_at < 0; ++i) {
                    life.tick(kDt);
                    if (life.finish_dispatches(psc)) finished_at = i;
                }
            } catch (const std::runtime_error& e) {
                threw = true;
                if (run == 0 && program->completion != apt::Completion::Unclassified)
                    std::printf("    %s: %s\n", path.c_str(), e.what());
            }
            if (run == 0 && program->completion == apt::Completion::TimeBound) {
                CHECK(!threw && finished_at > 0);
                if (!threw && finished_at > 0) ++time_bound_done;
                std::printf("    TIME_BOUND %s T_done %.4f finished at tick %d\n", path.c_str(),
                            program->deadline, finished_at);
            }
            if (run == 0 && program->completion == apt::Completion::Unclassified) {
                CHECK(threw);
                if (threw) ++unclassified_loud;
            }
            if (program->completion != apt::Completion::Unclassified) CHECK(!threw);
            CacheHash h;
            life.hash(h);
            digests[run] = h.digest();
            world.destroy(owner);
        }
        if (digests[0] == digests[1]) ++deterministic;
        CHECK(digests[0] == digests[1]);
    }
    std::printf("    %d templates: TIME_BOUND %d LIFETIME_SCALAR %d FULL_SCALAR %d NEVER_UNLESS_DEACTIVATED %d "
                "UNCLASSIFIED %d; T_done runs %d, loud UNCLASSIFIED %d, deterministic %d\n", found,
                counts[apt::Completion::TimeBound], counts[apt::Completion::LifetimeScalar],
                counts[apt::Completion::FullScalar], counts[apt::Completion::NeverUnlessDeactivated],
                counts[apt::Completion::Unclassified], time_bound_done, unclassified_loud, deterministic);
    CHECK_EQ(found, 68);
    CHECK_EQ(counts[apt::Completion::TimeBound], 4);
    CHECK_EQ(counts[apt::Completion::LifetimeScalar], 35);
    CHECK_EQ(counts[apt::Completion::FullScalar], 17);
    CHECK_EQ(counts[apt::Completion::NeverUnlessDeactivated], 12);
    CHECK_EQ(counts[apt::Completion::Unclassified], 0);
    CHECK_EQ(time_bound_done, 4);
    CHECK_EQ(unclassified_loud, 0);
}

// --- review follow-up (Devin, 2026-12-01) -------------------------------------
//
// Items 1-4 of the review describe a newer UE3 than Alice. These cases pin the
// retail Alice behaviour (cooked script and the lab's 0x826AC5F0 analysis) and
// the reference InitParticles/SetupEmitterDuration bodies, so a change toward
// the reviewed flow fails here.

namespace {
Object* pool_object(Fixture& f, const char* name) {
    Object* pool = f.make("AliceGame.AliceGameEmitterPool", name);
    return pool ? pool : f.make("Engine.EmitterPool", name);
}
std::vector<Object*> pool_list(Object* pool, const char* list) {
    Property* lp = pool->cls->find_prop(names().make(list));
    auto& arr = *reinterpret_cast<ScriptArray*>(pool->props + lp->offset);
    return std::vector<Object*>(static_cast<Object**>(arr.data), static_cast<Object**>(arr.data) + arr.num);
}
void pool_store(Object* pool, const char* list, const std::vector<Object*>& items) {
    Property* lp = pool->cls->find_prop(names().make(list));
    auto& arr = *reinterpret_cast<ScriptArray*>(pool->props + lp->offset);
    array_resize(arr, int32_t(items.size()), sizeof(Object*));
    if (!items.empty()) std::memcpy(arr.data, items.data(), items.size() * sizeof(Object*));
}
Object* spawn_emitter(Fixture& f, Object* pool, Object* system) {
    Object* result = nullptr;
    f.world->event_parms(pool, "SpawnEmitter",
        [&](Function* fn, uint8_t* parms) {
            for (Property* p : fn->own_props)
                if ((p->prop_flags & CPF_Parm) && names().str(p->name) == "EmitterTemplate")
                    std::memcpy(parms + p->offset, &system, sizeof system);
        },
        [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) std::memcpy(&result, parms + fn->return_prop->offset, sizeof result);
        });
    return result;
}
}  // namespace

// Item 1: Alice's GetPooledComponent takes the template only, and SpawnEmitter
// never calls ActivateSystem itself. One checkout through the real script is
// one activation.
TEST(particle_life_review_spawn_emitter_activates_once) {
    Fixture* f = fixture();
    if (!f) return;
    Function* gpc = static_cast<Function*>(f->lk.find("Engine.EmitterPool.GetPooledComponent"));
    CHECK(gpc);
    if (!gpc) return;
    int parms = 0;
    for (Property* p : gpc->own_props)
        if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm)) ++parms;
    CHECK_EQ(parms, 1);
    Object* pool = pool_object(*f, "SpawnPool");
    Object* system = f->system("SpawnSystem");
    f->life().set_program(system, program({{lod(1, 1.f, 1, 0.2f)}}));
    Object* psc = spawn_emitter(*f, pool, system);
    CHECK(psc);
    for (const auto& [k, n] : f->world->event_errors()) std::printf("    event error %s x%d\n", k.c_str(), n);
    if (!psc) return;
    CHECK_EQ(f->life().generation(psc), 1u);
    CHECK(flag(psc, "bIsActive"));
    f->life().give_back(pool, psc);
    pool_store(pool, "ActiveComponents", {});
    CHECK(spawn_emitter(*f, pool, system) == psc);
    CHECK_EQ(f->life().generation(psc), 2u);
    CHECK_EQ(f->life().kill_calls(psc).size(), size_t(1));  // same-template reuse force-kills
}

// Item 2: the free list is popped from the tail whatever the template.
TEST(particle_life_review_pool_tail_ignores_template) {
    Fixture* f = fixture();
    if (!f) return;
    Object* pool = pool_object(*f, "MixedPool");
    put<Object*>(pool, "PSCTemplate", f->psc("MixedModel"));
    Object* t1 = f->system("MixedT1");
    Object* t2 = f->system("MixedT2");
    f->life().set_program(t1, program({{lod(1, 1.f, 1, 0.2f)}}));
    f->life().set_program(t2, program({{lod(1, 1.f, 1, 0.2f)}}));
    Object* a = f->life().checkout(pool, t1);
    Object* b = f->life().checkout(pool, t2);
    pool_store(pool, "ActiveComponents", {});
    pool_store(pool, "PoolComponents", {a, b});
    CHECK(f->life().checkout(pool, t1) == b);
    CHECK(value<Object*>(b, "Template") == t1);
    CHECK(pool_list(pool, "PoolComponents") == std::vector<Object*>({a}));
}

// Item 3: SetLODLevel keeps LODLevel with a per-emitter fallback, while
// InitParticles on the next activation clamps LODLevel to the smallest emitter
// (reference UnParticleComponents.cpp, PreferredLODLevel).
TEST(particle_life_review_init_particles_clamps_lod) {
    Fixture* f = fixture();
    if (!f) return;
    Running r = start(*f, program({{lod(0, 1, 0, 1), lod(0, 1, 0, 1), lod(0, 1, 0, 1)}, {lod(0, 1, 0, 1)}}),
                      "InitClamp");
    f->life().set_lod(r.psc, 2);
    CHECK_EQ(value<int32_t>(r.psc, "LODLevel"), 2);
    CHECK_EQ(f->life().instance_lod(r.psc, 0), 2);
    CHECK_EQ(f->life().instance_lod(r.psc, 1), 0);
    f->life().activate(r.psc, false);
    CHECK_EQ(value<int32_t>(r.psc, "LODLevel"), 0);
    CHECK_EQ(f->life().instance_lod(r.psc, 0), 0);
    CHECK_EQ(f->life().instance_lod(r.psc, 1), 0);
}

TEST(particle_legacy_set_lod_rejects_stubs_and_non_array_distance_field) {
    auto* f = fixture();
    if (!f) return;
    // Test the fallback binding used when ParticleLife is not registered.
    // Temporarily restore the legacy bindings on this fixture's VM.
    register_engine_actor_natives(*f->vm, *f->world);
    auto* fn = static_cast<Function*>(f->lk.find("Engine.ParticleSystemComponent.SetLODLevel", "Function"));
    auto* psc = f->psc("LegacyLodPSC");
    auto* particle = f->system("LegacyLodTemplate");
    CHECK(fn && psc && particle);
    if (fn && psc && particle) {
        std::vector<uint8_t> parms(fn->parms_size);
        for (const auto* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Int)
                put_int(parms.data() + p->offset, 1);
        const auto call = [&](Object* self) { f->vm->call(self, fn, parms.data(), true); };
        Object stub_psc, stub_particle;
        stub_psc.cls = psc->cls;
        stub_particle.cls = particle->cls;
        put<int32_t>(psc, "LODLevel", 2);
        put<Object*>(psc, "Template", &stub_particle);
        call(&stub_psc);
        call(psc);
        CHECK_EQ(value<int32_t>(psc, "LODLevel"), 2);
        put<Object*>(psc, "Template", particle);
        auto* field = f->world->prop_of(particle, "LODDistances");
        CHECK(field && field->pk == PropKind::Array);
        if (field && field->pk == PropKind::Array) {
            auto& distances = *reinterpret_cast<ScriptArray*>(particle->props + field->offset);
            array_resize(distances, 2, sizeof(float));
            field->pk = PropKind::Float;
            call(psc);
            field->pk = PropKind::Array;
            CHECK_EQ(value<int32_t>(psc, "LODLevel"), 2);
            call(psc);
            CHECK_EQ(value<int32_t>(psc, "LODLevel"), 1);
        }
    }
    register_particle_natives(*f->vm, *f->world);
}

// Item 4: the spawn window uses CurrentDelay, which SetupEmitterDuration leaves
// at the last LOD's EmitterDelay. LOD 0 has a 0.5 s delay and LOD 1 none, so
// the t=0 burst fires on the first tick at LOD 0.
TEST(particle_life_review_delay_is_last_lod) {
    Fixture* f = fixture();
    if (!f) return;
    Lod delayed = lod(1, 2.f, 3, 1.f);
    delayed.delay = 0.5f;
    Lod plain = lod(1, 2.f, 3, 1.f);
    Running r = start(*f, program({{delayed, plain}}), "LastDelay");
    CHECK_EQ(f->life().instance_lod(r.psc, 0), 0);
    f->life().tick(kDt);
    CHECK_EQ(f->life().live_particles(r.psc), size_t(3));
}

// Fixes: the TIME_BOUND clock restarts with each generation, so the T_done
// check runs again; checkout reads the live Template property; ResetToDefaults
// restores bOverrideLODMethod from the pool archetype.
TEST(particle_life_review_clock_template_and_defaults) {
    Fixture* f = fixture();
    if (!f) return;
    Program p = program({{lod(1, 1.f, 1, 0.25f)}}, apt::Completion::TimeBound);
    p.deadline = 1.5f;  // wrong on purpose: every generation should report it
    std::FILE* trace = std::tmpfile();
    f->life().set_trace(trace);
    Running r = start(*f, p, "ClockReset");
    CHECK(ticks_until_finished(*f, r.psc, 90) > 0);
    f->life().activate(r.psc, false);
    CHECK(ticks_until_finished(*f, r.psc, 90) > 0);
    f->life().set_trace(nullptr);
    std::rewind(trace);
    int mismatches = 0;
    char line[1024];
    while (std::fgets(line, sizeof line, trace))
        if (std::strstr(line, "ClockReset") && std::strstr(line, " time_bound_mismatch ")) ++mismatches;
    std::fclose(trace);
    CHECK_EQ(mismatches, 2);  // one per generation

    Object* pool = pool_object(*f, "SyncPool");
    Object* model = f->psc("SyncModel");
    set_flag(model, "bOverrideLODMethod", true);
    put<Object*>(pool, "PSCTemplate", model);
    Object* t1 = f->system("SyncT1");
    Object* t2 = f->system("SyncT2");
    f->life().set_program(t1, program({{lod(1, 1.f, 1, 0.2f)}}));
    f->life().set_program(t2, program({{lod(1, 1.f, 1, 0.2f)}}));
    Object* c = f->life().checkout(pool, t1);
    CHECK(flag(c, "bOverrideLODMethod"));
    set_flag(c, "bOverrideLODMethod", false);
    put<Object*>(c, "Template", t2);  // a raw script assignment
    pool_store(pool, "ActiveComponents", {});
    f->life().give_back(pool, c);
    const size_t kills = f->life().kill_calls(c).size();
    CHECK(f->life().checkout(pool, t2) == c);
    CHECK_EQ(f->life().kill_calls(c).size(), kills + 1);  // same-template path
    CHECK(!flag(c, "bOverrideLODMethod"));               // that path keeps the flag
    f->life().give_back(pool, c);
    pool_store(pool, "ActiveComponents", {});
    CHECK(f->life().checkout(pool, t1) == c);           // different template
    CHECK(flag(c, "bOverrideLODMethod"));                // restored from the archetype
}

// Determinism: a component's tape draws depend on its own path and
// generation, not on how many components activated before it, so streamed
// levels may attach in any order. A random lifetime makes the draw visible.
TEST(particle_life_seed_ignores_attach_order) {
    Fixture* f = fixture();
    if (!f) return;
    Distribution random_life;
    random_life.source = Distribution::Source::Uniform;
    random_life.a = {0.2f, 0, 0};
    random_life.b = {3.0f, 0, 0};
    Lod l = lod(1, 0.1f, 6, 1.f);
    l.modules[0].value = random_life;
    auto finish_tick = [&](bool a_first) {
        ParticleLife life(*f->world, *f->vm, ParticleLifeConfig{});
        Object* system = f->system("OrderSystem");
        life.set_program(system, program({{l}}));
        Object* a = f->psc("OrderA");
        Object* b = f->psc("OrderB");
        for (Object* c : a_first ? std::vector<Object*>{a, b} : std::vector<Object*>{b, a}) {
            set_flag(c, "bAutoActivate", true);
            life.attached(c, f->actor());
            life.set_template(c, system);
        }
        for (int i = 1; i <= 200; ++i) {
            life.tick(kDt);
            if (life.finish_dispatches(a)) return i;
        }
        return -1;
    };
    // Same names in both runs: the paths match, the attach order does not.
    const int forward = finish_tick(true);
    const int reverse = finish_tick(false);
    CHECK(forward > 0);
    CHECK_EQ(forward, reverse);
}

namespace {

// The actor list and the records of the effects, with the reports that World and ParticleLife give.
struct OrderScene {
    std::vector<std::unique_ptr<Object>> pool;
    std::vector<Object*> actors, owners;
    uint64_t revision = 7;
    ParticleOrder order;
    explicit OrderScene(size_t objects) {
        for (size_t i = 0; i < objects; ++i) pool.push_back(std::make_unique<Object>());
    }
    Object* at(size_t i) { return pool[i].get(); }
    bool listed(Object* a) const { return std::find(actors.begin(), actors.end(), a) != actors.end(); }
    void come(Object* a) { actors.push_back(a); order.actor_moved(a, ++revision); }
    void go(Object* a) {
        for (uint32_t i = 0; i < owners.size(); ++i) if (owners[i] == a) own(i, nullptr);
        leave(a);
    }
    void leave(Object* a) {
        order.actor_moved(a, ++revision);
        actors.erase(std::find(actors.begin(), actors.end(), a));
    }
    void level_goes(size_t first, size_t count) {
        const auto from = actors.begin() + std::ptrdiff_t(first), to = from + std::ptrdiff_t(count);
        for (uint32_t i = 0; i < owners.size(); ++i) if (std::find(from, to, owners[i]) != to) own(i, nullptr);
        order.actor_moved(nullptr, ++revision);
        actors.erase(from, to);
    }
    void own(uint32_t record, Object* owner) {
        if (record == owners.size()) owners.push_back(nullptr);
        if (owners[record] == owner) return;
        order.owner_changed(record);
        owners[record] = owner;
    }
    using Rows = std::vector<std::pair<Object*, std::vector<uint32_t>>>;
    bool rebuild = false;
    Rows rows() {
        order.refresh(actors, revision, uint32_t(owners.size()), [&](uint32_t i) { return owners[i]; }, rebuild);
        Rows out;
        for (const auto& g : order.groups()) out.emplace_back(g.actor, *g.serials);
        return out;
    }
    // One pass over the actor list, as the order was made before.
    Rows expected() const {
        Rows out;
        for (Object* a : actors) {
            std::vector<uint32_t> mine;
            for (uint32_t i = 0; i < owners.size(); ++i) if (owners[i] == a) mine.push_back(i);
            if (!mine.empty()) out.emplace_back(a, std::move(mine));
        }
        return out;
    }
};

}  // namespace

// Within one tick an actor appears, another goes, and a third takes the address of the one that went.
TEST(particle_order_follows_an_arrival_a_departure_and_a_place_taken_again) {
    OrderScene s(8);
    for (size_t i = 0; i < 6; ++i) s.come(s.at(i));
    for (uint32_t i = 0; i < 6; ++i) s.own(i, s.at(5 - i));
    CHECK(s.rows() == s.expected());
    s.come(s.at(6));
    s.own(6, s.at(6));
    Object* gone = s.at(2);
    s.go(gone);
    s.come(gone);
    s.own(7, gone);
    const auto rows = s.rows();
    CHECK(rows == s.expected());
    CHECK_EQ(rows.size(), 7u);
    CHECK(rows.back().first == gone && rows.back().second == std::vector<uint32_t>{7});
    // A record moves to an owner early in the list, one goes to an actor that already has some.
    s.own(6, s.at(0));
    s.own(4, s.at(0));
    CHECK(s.rows() == s.expected());
    // An owner that is not in the list yet, then is.
    s.own(5, s.at(7));
    CHECK(s.rows() == s.expected());
    s.come(s.at(7));
    CHECK(s.rows() == s.expected());
    // A level goes: many actors at once, and only the revision tells.
    s.actors.erase(s.actors.begin(), s.actors.begin() + 3);
    ++s.revision;
    CHECK(s.rows() == s.expected());
    // The same, with an actor that comes after it in the same tick.
    s.actors.erase(s.actors.begin());
    ++s.revision;
    s.come(s.at(0));
    CHECK(s.rows() == s.expected());
}

TEST(particle_order_follows_a_level_that_goes) {
    OrderScene s(12);
    for (size_t i = 0; i < 10; ++i) s.come(s.at(i));
    for (uint32_t i = 0; i < 10; ++i) s.own(i, i % 3 ? s.at(i) : nullptr);
    CHECK(s.rows() == s.expected());
    CHECK_EQ(s.order.builds(), 1u);
    s.level_goes(2, 4);
    s.come(s.at(11));
    s.own(3, s.at(11));
    CHECK(s.rows() == s.expected());
    // One more leaves with an actor before and after it, one of them from the place of the level.
    s.go(s.at(7));
    s.level_goes(0, 2);
    s.come(s.at(3));
    s.own(4, s.at(3));
    CHECK(s.rows() == s.expected());
    CHECK_EQ(s.order.builds(), 1u);
    // A record of the level goes back to its actor after the actor left: it has no group.
    const uint32_t kept = 8;
    Object* gone = s.owners[kept];
    s.own(9, gone);
    s.level_goes(size_t(std::find(s.actors.begin(), s.actors.end(), gone) - s.actors.begin()), 1);
    s.own(kept, gone);
    CHECK(s.rows() == s.expected());
    CHECK_EQ(s.order.builds(), 1u);
    s.actors.pop_back();
    ++s.revision;  // nobody told
    CHECK(s.rows() == s.expected());
    CHECK_EQ(s.order.builds(), 2u);
}
// The switch gives the former cost: a whole build after a change, and none without one.
TEST(particle_order_switch_builds_only_after_a_change) {
    OrderScene s(6);
    s.rebuild = true;
    for (size_t i = 0; i < 4; ++i) s.come(s.at(i));
    for (uint32_t i = 0; i < 4; ++i) s.own(i, s.at(3 - i));
    for (int i = 0; i < 3; ++i) CHECK(s.rows() == s.expected());
    CHECK_EQ(s.order.builds(), 1u);
    s.come(s.at(4));
    for (int i = 0; i < 3; ++i) CHECK(s.rows() == s.expected());
    CHECK_EQ(s.order.builds(), 2u);
    s.own(1, s.at(4));
    s.go(s.at(0));
    for (int i = 0; i < 3; ++i) CHECK(s.rows() == s.expected());
    CHECK_EQ(s.order.builds(), 3u);
}
TEST(particle_order_equals_the_whole_list_after_random_changes) {
    OrderScene s(300);
    uint32_t seed = 1;
    const auto random = [&](size_t below) {
        seed = seed * 1664525u + 1013904223u;
        return size_t(seed >> 8) % below;
    };
    size_t followed = 0;
    for (int tick = 0; tick < 4000; ++tick) {
        // A change without a report, before the reported ones of this tick.
        if (tick % 211 == 0 && s.actors.size() > 4) { s.actors.erase(s.actors.begin() + 1); ++s.revision; }
        for (size_t n = random(tick % 97 ? 5 : 400); n-- > 0;) {
            Object* a = s.at(random(s.pool.size()));
            switch (random(9)) {
            case 0: case 1: if (!s.listed(a)) s.come(a); break;
            case 2: if (s.listed(a)) s.go(a); break;
            case 3: if (s.listed(a)) s.leave(a); break;  // its records stay for a moment
            case 4: if (s.owners.size() < 500) s.own(uint32_t(s.owners.size()), a); break;
            case 5: case 6: if (!s.owners.empty()) s.own(uint32_t(random(s.owners.size())), a); break;
            case 7: if (!s.owners.empty()) s.own(uint32_t(random(s.owners.size())), nullptr); break;
            case 8: if (s.actors.size() > 40 && !random(8)) s.level_goes(random(s.actors.size() - 9), 1 + random(9)); break;
            }
        }
        const auto rows = s.rows(), expected = s.expected();
        if (rows != expected) { CHECK(rows == expected); return; }
        followed += rows.size();
    }
    CHECK(followed > 100000);
}

// Unload: a Destroyed or Detach callback can create a particle component
// after the first removal pass (Streaming::unload_level widens the set before
// freeing). The lifecycle must drop it on the final set, before the free;
// otherwise a later object at the recycled address inherits the dead record.
TEST(particle_life_unload_drops_components_made_during_unload) {
    Fixture* f = fixture();
    if (!f) return;
    Object* actor = f->actor();
    Object* system = f->system("UnloadSystem");
    f->life().set_program(system, program({{lod(0, 1.f, 2, 0.5f)}}));
    // First pass, as Streaming::unload_level calls World::remove_level.
    ObjectSet first{actor};
    f->world->remove_level(first);
    // The callback creates a level-owned component and starts it.
    Class* psc_class = f->lk.find_class("Engine.ParticleSystemComponent");
    Object* late = f->vm->new_object(psc_class, actor, names().make("LatePSC"));
    set_flag(late, "bAutoActivate", true);
    f->life().attached(late, actor);
    f->life().set_template(late, system);
    CHECK_EQ(f->life().generation(late), 1u);
    // The free: unload_objects widens to runtime subobjects of the actor.
    const auto freed = f->vm->unload_objects(first);
    CHECK(freed.count(late) == 1);
    // Allocate until an object lands on the freed address.
    Object* reused = nullptr;
    std::vector<Object*> fresh;
    for (int i = 0; i < 256 && !reused; ++i) {
        Object* o = f->vm->new_object(psc_class, nullptr, names().make("FreshPSC"));
        fresh.push_back(o);
        if (o == late) reused = o;
    }
    if (!reused) std::printf("    note: the allocator did not reuse the address; stale-key check only\n");
    Object* probe = reused ? reused : late;
    CHECK_EQ(f->life().generation(probe), 0u);
    CHECK_EQ(f->life().instance_slots(probe), size_t(0));
    if (reused) {
        set_flag(reused, "bAutoActivate", true);
        f->life().set_template(reused, system);
        CHECK_EQ(f->life().generation(reused), 1u);  // a fresh record, not the dead one
    }
}

TEST(particle_life_world_descriptor_generation_and_mutable_names) {
    Linker lk;
    Vm vm(lk);
    World world(lk, vm);
    Class first, second;
    Property a, b;
    a.name = b.name = names().make("Rate");
    first.own_props = {&a};
    second.own_props = {&b};
    Object obj;
    obj.cls = &first;
    char field[] = "Rate";
    CHECK(world.prop_of(&obj, field) == &a);
    obj.cls = &second;
    CHECK(world.prop_of(&obj, field) == &b);
    field[0] = 'D';
    CHECK(!world.prop_of(&obj, field));
    field[0] = 'R';
    CHECK(world.prop_of(&obj, field) == &b);
    // Simulate a class address being recycled between linker generations.
    second.own_props = {&a};
    { Linker retired; }
    CHECK(world.prop_of(&obj, field) == &a);
}

TEST(particle_life_rebinds_replay_state_after_linker_generation) {
    Fixture* f = fixture();
    if (!f) return;
    auto* c = f->psc("ReboundFields");
    f->life().attached(c, f->actor());
    Class layout;
    layout.super = c->cls;
    Property old_field, new_field;
    old_field.name = new_field.name = names().make("ReplayState");
    old_field.pk = new_field.pk = PropKind::Byte;
    new_field.offset = 1;
    layout.own_props = {&old_field};
    auto* original_class = c->cls;
    auto* original_props = c->props;
    std::vector<uint8_t> bytes(size_t(original_class->props_size) + 2);
    bytes[1] = 1;
    c->cls = &layout;
    c->props = bytes.data();
    const bool before = f->life().has_completed(c);
    layout.own_props = {&new_field};
    { Linker retired; }
    const bool after = f->life().has_completed(c);
    bytes[1] = 0;
    const bool live = f->life().has_completed(c);
    c->cls = original_class;
    c->props = original_props;
    f->life().detached(c);
    CHECK(before && !after && live);
}

TEST(particle_life_visual_axes_reuse_tracks_live_owner_and_component) {
    Fixture me;
    Fixture* f = nullptr;
    if (const char* pack = std::getenv("ME_SIM_PERF_PACK")) {
        CHECK(me.load(std::string(pack) + "/plain", {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}));
        if (me.ok) f = &me;
    } else {
        f = fixture();
    }
    if (!f) return;
    ParticleLifeConfig config;
    config.visual = true;
    ParticleLife life(*f->world, *f->vm, config);
    auto* owner = f->actor();
    auto* c = f->psc("PoseCache");
    auto* system = f->system("PoseTemplate");
    auto p = program({{lod(0, 1.f, 1, .5f)}});
    p.visual = std::make_shared<const Program>(p);
    life.set_program(system, std::move(p));
    set_flag(c, "bAutoActivate", true);
    life.attached(c, owner);
    life.set_template(c, system);
    std::vector<VisualCommand> commands;
    auto step = [&]() {
        life.tick(kDt);
        life.take_visual_commands(commands);
        for (const auto& cmd : commands)
            if (cmd.action == VisualAction::Step) return cmd.pose;
        throw std::runtime_error("missing particle step");
    };
    set_flag(owner, "bHidden", false);
    set_flag(c, "HiddenGame", false);
    set_flag(c, "AbsoluteRotation", false);
    set_flag(c, "AbsoluteTranslation", false);
    put(c, "Rotation", Rot3{});
    put(owner, "Rotation", Rot3{});
    put(owner, "Location", Vec3{});
    put(c, "Translation", Vec3{5,0,0});
    const auto first = step();
    put(owner, "Location", Vec3{16,0,0});
    const auto moved = step();
    CHECK_EQ(moved.origin.x, first.origin.x + 16.f);
    CHECK(!std::memcmp(moved.axes, first.axes, sizeof moved.axes));
    put(owner, "Rotation", Rot3{0,16384,0});
    const auto turned = step();
    CHECK_NEAR(turned.axes[0].y, 1.f, 1e-5f);
    CHECK_NEAR(turned.origin.y, 5.f, 1e-5f);
    put(c, "Translation", Vec3{7,0,0});
    const auto shifted = step();
    CHECK_NEAR(shifted.origin.y, 7.f, 1e-5f);
    const auto repeated = step();
    CHECK(!std::memcmp(&shifted.origin, &repeated.origin, sizeof shifted.origin));
    set_flag(c, "AbsoluteTranslation", true);
    put(owner, "Rotation", Rot3{});
    CHECK_EQ(step().origin.x, 7.f);
    set_flag(c, "AbsoluteTranslation", false);
    CHECK_EQ(step().origin.x, 23.f);
    put(owner, "Rotation", Rot3{0,16384,0});
    CHECK_NEAR(step().origin.y, 7.f, 1e-5f);
    set_flag(c, "AbsoluteRotation", true);
    const auto absolute = step();
    CHECK_NEAR(absolute.axes[0].x, 1.f, 1e-5f);
    CHECK_EQ(absolute.origin.x, 23.f);
    CHECK_EQ(absolute.origin.y, 0.f);
    put(c, "Rotation", Rot3{0,-16384,0});
    const auto local = step();
    CHECK_NEAR(local.axes[0].y, -1.f, 1e-5f);

    // A static owner still sends visibility changes, without a Step.
    set_flag(owner, "bStatic", true);
    CHECK(!f->world->ticks_actor(owner));
    CHECK(f->world->actor_render_visible(owner));
    for (bool hide : {true, false}) {
        set_flag(owner, "bHidden", hide);
        life.tick(kDt);
        life.take_visual_commands(commands);
        CHECK_EQ(commands.size(), size_t(1));
        if (commands.size() == 1) {
            CHECK(commands[0].action == VisualAction::Show);
            CHECK_EQ(commands[0].shown, !hide);
        }
    }
    set_flag(owner, "bStatic", false);
    CHECK(f->world->ticks_actor(owner));
    CHECK_EQ(step().origin.x, 23.f);
}
