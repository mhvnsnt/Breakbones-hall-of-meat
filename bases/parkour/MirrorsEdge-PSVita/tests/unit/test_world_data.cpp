// Real-package tests for the engine world and the Engine natives: the AActor
// timer API, Spawn/Destroy, the transform natives and the actor iterators.
//
// They need the unpacked game packages (the user's own Xbox 360 copy) at
// kDataDir. When that directory is absent every case prints SKIP and passes,
// so the synthetic suites still run anywhere.
//
// The natives are driven two ways, both through the real VM code paths:
//  - a host-side parameter buffer for the event-style natives the World calls
//    (World::Spawn/Destroy/timers), and
//  - a hand-built caller stream in the VM's memory bytecode layout for the
//    natives script itself calls. The stream ends with EX_EndFunctionParms, so
//    the native's P_GET/P_FINISH readers see exactly what a compiled call
//    site gives them; AllActors additionally carries a real iterator body.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/checkpoint_runtime.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"
#include "suite_fixture.h"
#include "test_package_dir.h"

using namespace amr;

namespace {

// The user's unpacked packages; the tests skip when they are not there.
const char* kDataDir = amrtest::package_data_dir();

bool data_available() {
    std::FILE* f = std::fopen((std::string(kDataDir) + "/Engine.upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

// Loads the nine packages the first level needs once, links them and adopts the
// two level packages. The world is shared by the cases; each uses its own
// actors or cleans up what it spawns.
struct RealWorld {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    std::vector<std::string> levels{"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
    bool ok = false;
    std::string error;

    bool load() {
        if (!data_available()) return false;
        const char* packages[] = {"Core",     "Engine", "GameFramework", "IpDrv", "GFxUI",
                                  "Kynapse",  "AliceGame", "Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
        for (const char* name : packages) {
            auto p = Package::load_file(std::string(kDataDir) + "/" + name + ".upk", &error);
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
        if (!world->adopt_levels(levels, &error)) return false;
        ok = true;
        return true;
    }
};

RealWorld& shared() {
    auto& w = amrtest::suite_fixture<RealWorld>();
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        w.load();
    }
    return w;
}

bool skip_if_no_data() {
    if (data_available()) return false;
    amrtest::skip("%s is not present", kDataDir);
    return true;
}

Object* first_live_actor(World& w, bool need_non_static) {
    for (Object* a : w.actors()) {
        if (!w.is_live(a)) continue;
        if (need_non_static && w.get_bool(a, "bStatic")) continue;
        return a;
    }
    return nullptr;
}

bool is_actor_class(Class* c, Class* actor) {
    for (Class* k = c; k; k = k->super_class())
        if (k == actor) return true;
    return false;
}

// A concrete, non-static, deletable Actor subclass of the Engine package.
Class* find_spawnable_class(Linker& lk) {
    Class* actor = lk.find_class("Engine.Actor");
    if (!actor) return nullptr;
    auto usable = [&](Class* c) {
        if (!c || c == actor || !is_actor_class(c, actor)) return false;
        if (c->class_flags & 0x00000001u) return false;  // CLASS_Abstract
        if (!c->cdo || !c->cdo->props) return false;
        if (!c->package || c->package->name() != "Engine") return false;
        Property* st = c->find_prop(names().make("bStatic"));
        Property* nd = c->find_prop(names().make("bNoDelete"));
        if (!st || !nd) return false;
        return !bool_get(st, c->cdo->props + st->offset) && !bool_get(nd, c->cdo->props + nd->offset);
    };
    for (const char* name : {"Engine.CameraActor", "Engine.AmbientSound", "Engine.AccessControl"}) {
        Class* c = lk.find_class(name);
        if (usable(c)) return c;
    }
    for (Object* o : lk.objects()) {
        if (!o || o->kind != ObjKind::Class) continue;
        Class* c = static_cast<Class*>(o);
        if (usable(c)) return c;
    }
    return nullptr;
}

// --- caller bytecode for the natives script calls ---------------------------
// Memory layout, not disk layout: object references are 4-byte ids padded to
// 8 bytes and numbers are host-endian, exactly what Vm::step reads.
struct Caller {
    Linker& lk;
    std::vector<uint8_t> code;
    explicit Caller(Linker& l) : lk(l) {}

    uint32_t id(Object* o) const {
        const std::vector<Object*>& all = lk.objects();
        for (size_t i = 1; i < all.size(); ++i)
            if (all[i] == o) return uint32_t(i);
        return 0;
    }
    Caller& u8(uint8_t v) { code.push_back(v); return *this; }
    Caller& u16(uint16_t v) { uint8_t b[2]; std::memcpy(b, &v, 2); code.insert(code.end(), b, b + 2); return *this; }
    Caller& i32(int32_t v) { uint8_t b[4]; std::memcpy(b, &v, 4); code.insert(code.end(), b, b + 4); return *this; }
    Caller& f32(float v) { uint8_t b[4]; std::memcpy(b, &v, 4); code.insert(code.end(), b, b + 4); return *this; }
    Caller& obj(Object* o) { u8(EX_ObjectConst).i32(int32_t(id(o))).i32(0); return *this; }
    Caller& instance(Object* prop) { u8(EX_InstanceVariable).i32(int32_t(id(prop))).i32(0); return *this; }
    Caller& local(Object* prop) { u8(EX_LocalVariable).i32(int32_t(id(prop))).i32(0); return *this; }
    Caller& function(Object* fn) { u8(EX_FinalFunction).i32(int32_t(id(fn))).i32(0); return *this; }
    Caller& vec(Vec3 v) { u8(EX_VectorConst).f32(v.x).f32(v.y).f32(v.z); return *this; }
    Caller& rot(Rot3 r) { u8(EX_RotationConst).i32(r.pitch).i32(r.yaw).i32(r.roll); return *this; }
    Caller& byte(uint8_t v) { u8(EX_ByteConst).u8(v); return *this; }
    Caller& float_const(float v) { u8(EX_FloatConst).f32(v); return *this; }
    Caller& boolean(bool v) { u8(v ? EX_True : EX_False); return *this; }
    Caller& no_object() { u8(EX_NoObject); return *this; }
    Caller& end_parms() { u8(EX_EndFunctionParms); return *this; }
    Caller& int_one() { u8(EX_IntOne); return *this; }
    Caller& let() { u8(EX_Let); return *this; }
    size_t hole() { size_t at = code.size(); code.push_back(0); code.push_back(0); return at; }
    void patch(size_t at, uint16_t v) { std::memcpy(code.data() + at, &v, 2); }
};

// Runs a registered native over a caller stream. No caller Frame is stacked:
// the native reads the stream we assembled, like a compiled call site.
bool call_native(Vm& vm, Function* fn, Object* self, const Caller& c, uint8_t* result,
                 std::vector<uint8_t>* locals = nullptr) {
    NativeFn nf = vm.native_of(fn);
    if (!nf) return false;
    Frame f;
    f.node = fn;
    f.object = self;
    f.code = c.code.data();
    f.code_size = int32_t(c.code.size());
    f.locals = locals ? locals->data() : nullptr;
    nf(vm, f, self, result);
    return true;
}

Function* engine_function(Linker& lk, const char* path) {
    Object* o = lk.find(path);
    return o && o->kind == ObjKind::Function ? static_cast<Function*>(o) : nullptr;
}

}  // namespace

// --- timers -----------------------------------------------------------------
TEST(world_timers_real_packages) {
    if (skip_if_no_data()) return;
    RealWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    World& w = *r.world;
    Vm& vm = *r.vm;

    Object* a = first_live_actor(w, true);
    CHECK(a != nullptr);
    if (!a) return;

    // An obscure native of AActor is the timer body, so a fire is observable.
    static int fires = 0;
    fires = 0;
    Function* probe_fn = engine_function(r.lk, "Engine.Actor.SetLocationNoCheck");
    CHECK(probe_fn != nullptr);
    NativeFn saved = probe_fn ? vm.native_of(probe_fn) : nullptr;
    CHECK(saved != nullptr);
    if (!probe_fn || !saved) return;
    vm.register_native("Engine.Actor.SetLocationNoCheck",
                       [](Vm&, Frame&, Object*, uint8_t*) { ++fires; });

    const Name func = names().make("SetLocationNoCheck");
    w.set_timer(a, 0.25f, true, func, nullptr);
    CHECK(w.is_timer_active(a, func, nullptr));
    CHECK_NEAR(w.timer_rate(a, func, nullptr), 0.25, 1e-6);
    CHECK_NEAR(w.timer_count(a, func, nullptr), 0.0, 1e-6);

    // dt == rate exactly: the accumulator is 0.25 then 0.50, and every second
    // tick fires twice (Rate < Count, calls = Count / Rate).
    for (int i = 0; i < 8; ++i) w.tick(0.25f);
    CHECK_EQ(fires, 8);
    CHECK(w.is_timer_active(a, func, nullptr));
    CHECK_NEAR(w.timer_rate(a, func, nullptr), 0.25, 1e-6);

    // Clearing sets Rate to 0; the next tick drops the entry.
    w.clear_timer(a, func, nullptr);
    CHECK(!w.is_timer_active(a, func, nullptr));
    w.tick(0.25f);
    CHECK_EQ(w.timer_count(a, func, nullptr), -1.f);

    // A non-looping timer fires once and is removed.
    const int before = fires;
    w.set_timer(a, 0.1f, false, func, nullptr);
    w.tick(0.25f);
    CHECK_EQ(fires, before + 1);
    CHECK(!w.is_timer_active(a, func, nullptr));
    CHECK_EQ(w.timer_count(a, func, nullptr), -1.f);

    vm.register_native("Engine.Actor.SetLocationNoCheck", saved);
}

// AlicePawn.RevertDeathRagdoll is a native timer body with a cooked script.
// Its dispatch must not change when checkpoint storage is attached.
TEST(world_native_timer_dispatch_does_not_depend_on_storage) {
    if (skip_if_no_data()) return;
    RealWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    World& w = *r.world;
    Vm& vm = *r.vm;

    Object* a = first_live_actor(w, true);
    Class* pawn_class = r.lk.find_class("AliceGame.AlicePawn");
    Function* fn = engine_function(r.lk, "AliceGame.AlicePawn.RevertDeathRagdoll");
    CHECK(a && pawn_class && fn);
    if (!a || !pawn_class || !fn) return;
    CHECK((fn->func_flags & FUNC_Native) && !fn->script.empty());
    Object* target = vm.new_object(pawn_class, w.world_info()->outer, names().make("TimerStoragePawn"));
    CHECK(target != nullptr);
    if (!target) return;

    static int fires = 0;
    const NativeFn saved = vm.native_of(fn);
    vm.register_native("AliceGame.AlicePawn.RevertDeathRagdoll",
                       [](Vm& v, Frame& f, Object*, uint8_t*) { v.finish(f); ++fires; });
    const auto errors = [&] {
        int n = 0;
        for (const auto& [key, count] : w.event_errors())
            if (key.rfind("timer RevertDeathRagdoll", 0) == 0) n += count;
        return n;
    };
    CheckpointRuntime storage((std::filesystem::temp_directory_path() / "amr-timer-storage").string(),
                              nullptr, {}, "unit");
    const Name func = names().make("RevertDeathRagdoll");
    for (bool with_storage : {false, true}) {
        fires = 0;
        const int before = errors();
        w.checkpoint_runtime = with_storage ? &storage : nullptr;
        w.set_timer(a, 0.1f, false, func, target);
        w.tick(0.25f);
        CHECK_EQ(fires, 1);
        CHECK_EQ(errors(), before);
    }
    w.checkpoint_runtime = nullptr;
    if (saved) vm.register_native("AliceGame.AlicePawn.RevertDeathRagdoll", saved);
}

// --- Spawn / Destroy --------------------------------------------------------
TEST(world_spawn_destroy_real_packages) {
    if (skip_if_no_data()) return;
    RealWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    World& w = *r.world;

    Class* cls = find_spawnable_class(r.lk);
    CHECK(cls != nullptr);
    if (!cls) return;
    std::printf("    spawning %s\n", cls->path().c_str());

    w.tick(0.5f);
    const size_t before = w.actors().size();
    const Vec3 loc{100.f, -200.f, 300.f};
    const Rot3 rot{0, 16384, 0};
    std::string why;
    Object* a = w.spawn(cls, nullptr, Name{}, loc, rot, nullptr, &why);
    if (!a) std::printf("    spawn refused: %s\n", why.c_str());
    CHECK(a != nullptr);
    if (!a) return;

    CHECK_EQ(w.actors().size(), before + 1);
    CHECK(w.is_live(a));
    const Vec3 got = w.get_vec(a, "Location");
    CHECK_NEAR(got.x, loc.x, 1e-4);
    CHECK_NEAR(got.y, loc.y, 1e-4);
    CHECK_NEAR(got.z, loc.z, 1e-4);
    CHECK_EQ(w.get_rot(a, "Rotation").yaw, rot.yaw);
    CHECK(w.get_object(a, "WorldInfo") == w.world_info());
    CHECK_NEAR(w.get_float(a, "CreationTime"), float(w.time()), 1e-4);

    CHECK(w.destroy(a));
    CHECK(!w.is_live(a));
    CHECK_EQ(w.actors().size(), before);
    CHECK(w.get_bool(a, "bDeleteMe"));
}

// --- transform and state natives -------------------------------------------
TEST(world_transform_natives_real_packages) {
    if (skip_if_no_data()) return;
    RealWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    World& w = *r.world;
    Vm& vm = *r.vm;

    Object* a = first_live_actor(w, false);
    CHECK(a != nullptr);
    if (!a) return;

    Function* set_loc = engine_function(r.lk, "Engine.Actor.SetLocation");
    Function* set_rot = engine_function(r.lk, "Engine.Actor.SetRotation");
    Function* set_hidden = engine_function(r.lk, "Engine.Actor.SetHidden");
    Function* set_physics = engine_function(r.lk, "Engine.Actor.SetPhysics");
    Function* set_collision = engine_function(r.lk, "Engine.Actor.SetCollision");
    Function* set_scale = engine_function(r.lk, "Engine.Actor.SetDrawScale");
    Function* set_tick = engine_function(r.lk, "Engine.Actor.SetTickIsDisabled");
    CHECK(set_loc && set_rot && set_hidden && set_physics && set_collision && set_scale && set_tick);
    if (!(set_loc && set_rot && set_hidden && set_physics && set_collision && set_scale && set_tick))
        return;

    uint8_t result[16] = {0};

    const Vec3 loc{11.f, 22.f, 33.f};
    {
        Caller c(r.lk);
        c.vec(loc).end_parms();
        CHECK(call_native(vm, set_loc, a, c, result));
    }
    const Vec3 got = w.get_vec(a, "Location");
    CHECK_NEAR(got.x, loc.x, 1e-4);
    CHECK_NEAR(got.y, loc.y, 1e-4);
    CHECK_NEAR(got.z, loc.z, 1e-4);
    CHECK(result[0] != 0);  // returned true

    const Rot3 rot{100, 200, 300};
    {
        Caller c(r.lk);
        c.rot(rot).end_parms();
        CHECK(call_native(vm, set_rot, a, c, result));
    }
    CHECK_EQ(w.get_rot(a, "Rotation").pitch, rot.pitch);
    CHECK_EQ(w.get_rot(a, "Rotation").yaw, rot.yaw);
    CHECK_EQ(w.get_rot(a, "Rotation").roll, rot.roll);
    CHECK(result[0] != 0);

    const bool hidden_before = w.get_bool(a, "bHidden");
    {
        Caller c(r.lk);
        c.boolean(!hidden_before).end_parms();
        CHECK(call_native(vm, set_hidden, a, c, result));
    }
    CHECK_EQ(w.get_bool(a, "bHidden"), !hidden_before);

    {
        Caller c(r.lk);
        c.byte(4).end_parms();  // PHYS_Flying
        CHECK(call_native(vm, set_physics, a, c, result));
    }
    Property* physics = w.prop("Physics");
    CHECK(physics != nullptr && physics->pk == PropKind::Byte);
    if (physics) CHECK_EQ(int(a->props[physics->offset]), 4);

    {
        Caller c(r.lk);
        c.boolean(true).boolean(true).boolean(true).end_parms();
        CHECK(call_native(vm, set_collision, a, c, result));
    }
    CHECK(w.get_bool(a, "bCollideActors"));
    CHECK(w.get_bool(a, "bBlockActors"));
    CHECK(w.get_bool(a, "bIgnoreEncroachers"));

    {
        Caller c(r.lk);
        c.float_const(2.5f).end_parms();
        CHECK(call_native(vm, set_scale, a, c, result));
    }
    CHECK_NEAR(w.get_float(a, "DrawScale"), 2.5, 1e-6);

    {
        Caller c(r.lk);
        c.boolean(true).end_parms();
        CHECK(call_native(vm, set_tick, a, c, result));
    }
    CHECK(w.get_bool(a, "bTickIsDisabled"));
}

// --- SetTickIsDisabled freezes the whole per-actor tick ---------------------
TEST(world_tick_disabled_freezes_state_code_and_timers) {
    if (skip_if_no_data()) return;
    RealWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    World& w = *r.world;
    Vm& vm = *r.vm;

    // A concrete Pawn: Engine.Pawn's Dying state code is Sleep, then the
    // empty PlayDyingSound, then Stop, so state code progress is observable
    // through the Sleep native and finishes deterministically.
    Class* cls = r.lk.find_class("Engine.MatineePawn");
    CHECK(cls != nullptr);
    if (!cls) return;
    std::string why;
    Object* a = w.spawn(cls, nullptr, Name{}, Vec3{}, Rot3{}, nullptr, &why);
    if (!a) std::printf("    spawn refused: %s\n", why.c_str());
    CHECK(a != nullptr);
    if (!a) return;

    State* dying = nullptr;
    if (Class* pawn = r.lk.find_class("Engine.Pawn")) {
        const Name dying_name = names().make("Dying");
        for (Field* fl = pawn->children; fl; fl = fl->next)
            if (fl->kind == ObjKind::State && fl->name == dying_name)
                dying = static_cast<State*>(fl);
    }
    CHECK(dying != nullptr);
    if (!dying) return;

    // Park the pawn in the Dying state code at the Begin label without firing
    // BeginState: the first statement is the latent Sleep call.
    StateFrame& sf = vm.state_of(a);
    sf.state = dying;
    sf.node = dying;
    sf.code_offset = 0;
    ++sf.epoch;

    // Probe bodies for the timer and the state code's Sleep. Sleep keeps its
    // real behavior for every other actor.
    static int fires = 0, sleeps = 0;
    static Object* test_actor = nullptr;
    fires = sleeps = 0;
    test_actor = a;
    Function* probe_fn = engine_function(r.lk, "Engine.Actor.SetLocationNoCheck");
    Function* sleep_fn = engine_function(r.lk, "Engine.Actor.Sleep");
    CHECK(probe_fn != nullptr && sleep_fn != nullptr);
    if (!probe_fn || !sleep_fn) return;
    NativeFn saved_probe = vm.native_of(probe_fn);
    NativeFn saved_sleep = vm.native_of(sleep_fn);
    CHECK(saved_probe != nullptr && saved_sleep != nullptr);
    if (!saved_probe || !saved_sleep) return;
    vm.register_native("Engine.Actor.SetLocationNoCheck",
                       [](Vm&, Frame&, Object*, uint8_t*) { ++fires; });
    vm.register_native("Engine.Actor.Sleep", [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        float seconds = vm.get_float(f);
        vm.finish(f);
        if (self == test_actor) {
            ++sleeps;
            int polls = 0;
            vm.state_of(self).latent = [polls](float) mutable { return ++polls >= 2; };
        } else {
            float left = seconds;
            vm.state_of(self).latent = [left](float dt) mutable {
                left -= dt;
                return left < 0.5f * dt;
            };
        }
    });

    // Enabled: the state code runs to the latent; with rate 0.3 and dt 0.25
    // the timer has not fired yet (Count 0.25 < Rate 0.3).
    w.set_timer(a, 0.3f, true, names().make("SetLocationNoCheck"), nullptr);
    w.tick(0.25f);
    CHECK_EQ(sleeps, 1);
    CHECK_EQ(fires, 0);
    CHECK(bool(sf.latent));
    CHECK(sf.code_offset > 0);
    CHECK_NEAR(w.timer_count(a, names().make("SetLocationNoCheck"), nullptr), 0.25, 1e-6);

    // Disabled: the actor is out of the tick, as UE3's tickable list, so the
    // latent is not polled, the state code does not resume, and the timer's
    // Count does not advance.
    w.set_bool(a, "bTickIsDisabled", true);
    for (int i = 0; i < 4; ++i) w.tick(0.25f);
    CHECK_EQ(sleeps, 1);
    CHECK_EQ(fires, 0);
    CHECK(bool(sf.latent));  // never polled
    CHECK_NEAR(w.timer_count(a, names().make("SetLocationNoCheck"), nullptr), 0.25, 1e-6);

    // Re-enabled: the latent is polled again (first poll still waits, the
    // timer fires), and the next tick ends the latent and the state code
    // resumes to its end (Stop leaves no code position).
    w.set_bool(a, "bTickIsDisabled", false);
    w.tick(0.25f);
    CHECK_EQ(sleeps, 1);
    CHECK(bool(sf.latent));
    CHECK_EQ(fires, 1);
    w.tick(0.25f);
    CHECK_EQ(sleeps, 1);
    CHECK(!bool(sf.latent));
    CHECK_EQ(sf.code_offset, -1);
    CHECK_EQ(fires, 2);
    CHECK(w.is_timer_active(a, names().make("SetLocationNoCheck"), nullptr));

    w.clear_timer(a, names().make("SetLocationNoCheck"), nullptr);
    vm.register_native("Engine.Actor.SetLocationNoCheck", saved_probe);
    vm.register_native("Engine.Actor.Sleep", saved_sleep);
    CHECK(w.destroy(a));
}

// --- iterators --------------------------------------------------------------
namespace {

// foreach AllActors/DynamicActors(BaseClass, A, InterfaceClass) { Count += 1; }
// The loop body adds one to a local int through the Core Add_IntInt native.
struct IterProbe {
    int32_t count = 0;
    Object* last = nullptr;
};

IterProbe run_actor_iterator(Linker& lk, Vm& vm, World& w, Function* iter, Object* base,
                             Object* self, bool has_interface_arg) {
    IterProbe out;
    Function* add = engine_function(lk, "Core.Object.Add_IntInt");
    if (!iter || !add) return out;
    Property* counter_prop = nullptr;
    for (Property* p : add->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Int) {
            counter_prop = p;
            break;
        }
    Property* out_prop = nullptr;
    for (Property* p : iter->own_props)
        if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) && !(p->prop_flags & CPF_ReturnParm)) {
            out_prop = p;
            break;
        }
    if (!counter_prop || !out_prop) return out;

    Caller c(lk);
    c.obj(base).local(out_prop);
    if (has_interface_arg) c.no_object();
    c.end_parms();
    const size_t hole = c.hole();
    c.let().local(counter_prop).function(add).local(counter_prop).int_one().end_parms();
    c.u8(EX_IteratorNext);
    c.patch(hole, uint16_t(c.code.size()));
    c.u8(EX_IteratorPop);

    std::vector<uint8_t> locals(32, 0);
    call_native(vm, iter, self, c, nullptr, &locals);
    int32_t n = 0;
    std::memcpy(&n, locals.data() + counter_prop->offset, 4);
    Object* last = nullptr;
    std::memcpy(&last, locals.data() + out_prop->offset, sizeof last);
    out.count = n;
    out.last = last;
    return out;
}

}  // namespace

TEST(world_actor_iterators_real_packages) {
    if (skip_if_no_data()) return;
    RealWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    World& w = *r.world;
    Vm& vm = *r.vm;

    Object* self = first_live_actor(w, false);
    Class* actor_class = r.lk.find_class("Engine.Actor");
    Function* all = engine_function(r.lk, "Engine.Actor.AllActors");
    Function* dynamic = engine_function(r.lk, "Engine.Actor.DynamicActors");
    Function* local_pcs = engine_function(r.lk, "Engine.Actor.LocalPlayerControllers");
    CHECK(self != nullptr && actor_class != nullptr && all && dynamic && local_pcs);
    if (!self || !actor_class || !all || !dynamic || !local_pcs) return;

    size_t live = 0, non_static = 0;
    for (Object* a : w.actors()) {
        if (!w.is_live(a)) continue;
        ++live;
        if (!w.get_bool(a, "bStatic")) ++non_static;
    }
    CHECK(live > 0);

    IterProbe all_out = run_actor_iterator(r.lk, vm, w, all, actor_class, self, true);
    CHECK_EQ(size_t(all_out.count), live);
    CHECK(all_out.last == nullptr);  // a loop that has met all leaves its variable at None, PC 0x00ef3860

    IterProbe dyn_out = run_actor_iterator(r.lk, vm, w, dynamic, actor_class, self, true);
    CHECK_EQ(size_t(dyn_out.count), non_static);

    // LocalPlayerControllers has no local player in this runtime: zero yields.
    IterProbe pc_out = run_actor_iterator(r.lk, vm, w, local_pcs, actor_class, self, false);
    CHECK_EQ(pc_out.count, 0);
    CHECK(pc_out.last == nullptr);
}

// --- small WorldInfo / component queries ------------------------------------
TEST(world_query_natives_real_packages) {
    if (skip_if_no_data()) return;
    RealWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    World& w = *r.world;

    Function* console = engine_function(r.lk, "Engine.WorldInfo.IsConsoleBuild");
    CHECK(console != nullptr);
    if (!console) return;
    uint8_t result[4] = {0};
    {
        Caller c(r.lk);  // ConsoleType omitted: defaults to CONSOLE_Any
        c.end_parms();
        CHECK(call_native(vm, console, w.world_info(), c, result));
    }
    CHECK(result[0] != 0);
    {
        Caller c(r.lk);
        c.byte(2).end_parms();  // a non-Xbox console type
        CHECK(call_native(vm, console, w.world_info(), c, result));
    }
    CHECK(result[0] == 0);
}

TEST(world_class_index_tracks_order_and_membership) {
    if (skip_if_no_data()) return;
    auto& r = shared(); CHECK(r.ok); if (!r.ok) return;
    auto& w = *r.world;
    Class* cls = find_spawnable_class(r.lk); CHECK(cls); if (!cls) return;
    auto indexed = [&](Class* base) {
        std::vector<Object*> out; size_t cursor = 0;
        while (Object* a = w.next_actor_of_class(base, &cursor)) out.push_back(a);
        return out;
    };
    auto scan = [&](Class* base) {
        std::vector<Object*> out;
        for (Object* a : w.actors()) if (a && a->is_a(base)) out.push_back(a);
        return out;
    };
    CHECK(indexed(cls) == scan(cls));
    std::string why;
    Object* a = w.spawn(cls, nullptr, Name{}, Vec3{}, Rot3{}, nullptr, &why);
    CHECK(a); if (!a) return;
    CHECK(indexed(cls) == scan(cls));
    // Direct property changes are deliberately not cached by the class index.
    w.set_bool(a, "bTickIsDisabled", true);
    CHECK(indexed(cls) == scan(cls));
    size_t cursor = w.actors().size() - 1;
    CHECK(w.next_actor_of_class(cls, &cursor) == a);
    Object* b = w.spawn(cls, nullptr, Name{}, Vec3{}, Rot3{}, nullptr, &why);
    CHECK(b); CHECK(w.next_actor_of_class(cls, &cursor) == b);
    CHECK(w.destroy(a)); CHECK(indexed(cls) == scan(cls));
    CHECK(w.destroy(b)); CHECK(indexed(cls) == scan(cls));
}
