// TV-0050 uses the real cooked state/event bytecode. Spies at effect and
// animation boundaries keep the static vectors independent of rendered assets.
#include "core/animtree.h"
#include "core/instance.h"
#include "core/natives_engine.h"
#include "core/natives_gfx.h"
#include "core/props.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"
#include "suite_fixture.h"

#include <cstdlib>
#include <cstring>

using namespace amr;

namespace {

Linker* death_packages() {
    static const char* dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) {
        amrtest::skip("TV-0050 requires AMR_PACKAGE_DIR");
        return nullptr;
    }
    auto& linker = amrtest::suite_fixture<Linker>();
    static const bool ready = [&] {
        for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"}) {
            std::string error;
            auto p = Package::load_file(std::string(dir) + "/" + name + ".upk", &error);
            CHECK(p != nullptr);
            if (!p) return false;
            linker.add_package(std::move(p));
        }
        linker.link();
        CHECK(instantiate_all(linker, nullptr));
        return true;
    }();
    return ready ? &linker : nullptr;
}

template <class T>
T read(const uint8_t* base, const Property* p) {
    T value{};
    CHECK(p && base);
    if (p && base) std::memcpy(&value, base + p->offset, sizeof value);
    return value;
}

template <class T>
void write(uint8_t* base, const Property* p, T value) {
    CHECK(p && base);
    if (p && base) std::memcpy(base + p->offset, &value, sizeof value);
}

Property* member(const Struct* s, const char* name) { return s->find_prop(names().make(name)); }

struct Fixture {
    Linker& lk;
    Vm vm;
    World world;
    Object *alice, *pc, *game, *wi, *mesh, *hud;
    Object *emitter = nullptr, *played_sound = nullptr, *played_template = nullptr;
    Object* hud_controller = nullptr;
    int spawns = 0, deaths = 0, reverts = 0, reset_calls = 0;
    int socket_queries = 0, bone_queries = 0;
    int move = -1;
    struct Particle { Object* type; Vec3 location; Rot3 rotation; bool destroy; };
    std::vector<Particle> particles;
    // The test runner is serial. Restore script flags after each spy so the
    // package can be reused by the next vector without changing its bytecode.
    std::vector<std::pair<Function*, uint32_t>> changed_flags;
    static Fixture* current;

    explicit Fixture(Linker& l) : lk(l), vm(l), world(l, vm) {
        current = this;
        vm.register_core_natives();
        world.register_natives();
        register_engine_actor_natives(vm, world);
        register_gfx_natives(vm);
        register_anim_natives(vm, world);
        alice = object("AliceGame.AlicePawn");
        pc = object("AliceGame.AlicePlayerController");
        game = object("AliceGame.AliceGameInfo");
        wi = object("Engine.WorldInfo");
        mesh = object("Engine.SkeletalMeshComponent");
        hud = object("AliceGame.AliceGFxMovie_HUD");
        write(alice->props, world.prop_of(alice, "Mesh"), mesh);
        world.set_object(alice, "Controller", pc);
        world.set_object(alice, "WorldInfo", wi);
        world.set_object(pc, "MyAlicePawn", alice);
        world.set_object(pc, "Pawn", alice);
        world.set_object(pc, "WorldInfo", wi);
        world.set_object(wi, "Game", game);
        if (hud) {
            // The HUD's authored SWF identity may be an unresolved import.
            // Use the canonical movie name when loading script-only packages.
            if (!world.get_object(hud, "MovieInfo"))
                world.set_object(hud, "MovieInfo", object("GFxUI.GFxMovieInfo", "HUD"));
            CHECK(world.ui().open(hud, false));
        }
    }

    ~Fixture() {
        for (const auto& [fn, flags] : changed_flags) fn->func_flags = flags;
        for (const auto& [error, count] : world.event_errors())
            std::printf("    unexpected script error (%d): %s\n", count, error.c_str());
        CHECK(world.event_errors().empty());
        current = nullptr;
    }

    Object* object(const char* type, const char* name = "") {
        auto* c = lk.find_class(type);
        CHECK(c != nullptr);
        return c ? vm.new_object(c, nullptr, names().make(name)) : nullptr;
    }

    void bind(Function* fn, NativeFn spy) {
        CHECK(fn != nullptr);
        if (!fn) return;
        changed_flags.emplace_back(fn, fn->func_flags);
        fn->func_flags |= FUNC_Native;
        CHECK(vm.register_native(fn->path(), spy));
    }

    void bind(Object* o, const char* name, NativeFn spy) {
        bind(vm.find_function(o, names().make(name)), spy);
    }

    void health(int32_t value) { write(alice->props, world.prop_of(alice, "Health"), value); }
    int32_t health() { return read<int32_t>(alice->props, world.prop_of(alice, "Health")); }

    void respawn_level(uint8_t level) {
        auto* p = world.prop_of(pc, "respawn_info");
        write(pc->props + p->offset, member(prop_struct_type(p), "Level"), level);
    }

    void call(Object* self, const char* name) { CHECK(world.event(self, name)); }

    void check_one_shot(Object* owner, const char* name, float rate) {
        CHECK_EQ(world.timer_rate(owner, names().make(name), nullptr), rate);
        const auto* timers = world.prop_of(owner, "Timers");
        const auto* inner = prop_inner(timers);
        const auto* type = prop_struct_type(inner);
        const auto& a = *reinterpret_cast<const ScriptArray*>(owner->props + timers->offset);
        int matches = 0;
        for (int32_t i = 0; i < a.num; ++i) {
            const auto* row = static_cast<const uint8_t*>(a.data) + i * prop_element_stride(inner);
            if (read<Name>(row, member(type, "FuncName")) != names().make(name)) continue;
            const auto* loop = member(type, "bLoop");
            CHECK(!bool_get(loop, row + loop->offset));
            CHECK(read<Object*>(row, member(type, "TimerObj")) == owner);
            ++matches;
        }
        CHECK_EQ(matches, rate > 0.f ? 1 : 0);
    }

    void spy_spawn_and_sound() {
        bind(alice, "Spawn", [](Vm& vm, Frame& f, Object*, uint8_t* r) {
            const auto cls = vm.get_object(f);
            CHECK(cls && names().str(cls->name) == "EmitterSpawnable");
            vm.get_object(f);
            vm.get_name(f);
            Vec3 loc;
            Rot3 rot;
            vm.get_struct(f, &loc, sizeof loc);
            vm.get_struct(f, &rot, sizeof rot);
            vm.get_object(f);
            vm.get_bool(f);
            vm.finish(f);
            ++current->spawns;
            put_object(r, current->emitter);
        });
        bind(alice, "PlaySound", [](Vm& vm, Frame& f, Object*, uint8_t*) {
            current->played_sound = vm.get_object(f);
            vm.get_bool(f);
            vm.get_bool(f);
            vm.get_bool(f);
            Vec3 loc;
            vm.get_struct(f, &loc, sizeof loc);
            vm.get_bool(f);
            vm.finish(f);
        });
    }

    ScriptDelegate delegate() {
        if (!emitter) return {};
        Object* component = read<Object*>(emitter->props, world.prop_of(emitter, "ParticleSystemComponent"));
        if (!component) return {};
        return read<ScriptDelegate>(component->props,
            world.prop_of(component, "__OnSystemFinished__Delegate"));
    }

    void prepare_emitter(bool exists, bool has_template) {
        world.set_object(alice, "DeathParticle", has_template ? object("Engine.ParticleSystem") : nullptr);
        world.set_object(alice, "DeathSound", object("Engine.SoundCue"));
        if (!exists) return;
        emitter = object("Engine.EmitterSpawnable");
        write(emitter->props, world.prop_of(emitter, "ParticleSystemComponent"),
              object("Engine.ParticleSystemComponent"));
        bind(emitter, "SetTemplate", [](Vm& vm, Frame& f, Object*, uint8_t*) {
            current->played_template = vm.get_object(f);
            CHECK(vm.get_bool(f));
            vm.finish(f);
        });
    }
};

Fixture* Fixture::current = nullptr;

void begin(int hp, uint8_t level, float delay, bool lethal, bool camera) {
    auto* lk = death_packages();
    if (!lk) return;
    Fixture t(*lk);
    auto& w = t.world;
    t.health(hp);
    t.respawn_level(level);
    t.spy_spawn_and_sound();
    t.prepare_emitter(false, true);
    t.bind(t.alice, "DoSpecialMove", [](Vm& vm, Frame& f, Object*, uint8_t* r) {
        Fixture::current->move = vm.get_byte(f);
        CHECK(vm.get_bool(f));
        vm.get_object(f);
        vm.get_int(f);
        vm.finish(f);
        put_bool(r, true);
    });
    w.set_float(t.alice, "DeathRagdollDelay", delay);
    w.set_byte(t.alice, "Physics", 1);
    w.set_bool(t.alice, "bCollideActors", true);
    w.set_bool(t.pc, "bConfirmToRespawn", true);
    auto* before = t.object("Engine.CameraAnim");
    auto* death = t.object("Engine.CameraAnim");
    w.set_object(t.alice, "CurrentCameraAnim", before);
    w.set_object(t.alice, "DeathCamera", death);
    CHECK(w.get_object(t.alice, "DeathCamera") == death);
    CHECK(t.vm.goto_state_core(t.pc, names().make("Dead"), false, false) == Vm::GotoResult::Success);
    CHECK_EQ(w.get_byte(t.alice, "Physics"), 0);
    CHECK(!w.get_bool(t.alice, "bCollideActors"));
    CHECK(!w.get_bool(t.pc, "bConfirmToRespawn"));
    t.check_one_shot(t.alice, "PlayDeathRagdoll", delay);
    t.check_one_shot(t.pc, "PlayDeadEffect", lethal ? 0.5715000033378601f : 0.f);
    CHECK_EQ(t.move, lethal ? 67 : -1);
    CHECK(w.get_name(w.game_engine(), "StartStateName") ==
          names().make(lethal ? "AliceRespawn" : "PlayerWalking"));
    CHECK(w.get_object(t.alice, "CurrentCameraAnim") == (camera ? death : before));
    CHECK_EQ(t.spawns, camera ? 1 : 0);
}

void pawn_timer(bool revert, bool material, int hp, bool walking, bool fps, bool collision) {
    auto* lk = death_packages();
    if (!lk) return;
    Fixture t(*lk);
    auto& w = t.world;
    t.bind(t.alice, "PlayDeathParticleAndSound", [](Vm& vm, Frame& f, Object*, uint8_t*) {
        // The script event has locals, so a native spy uses no parameters.
        (void)vm; (void)f;
        ++Fixture::current->deaths;
    });
    t.bind(t.alice, "RevertDeathMaterial", [](Vm&, Frame&, Object*, uint8_t*) {
        ++Fixture::current->reverts;
    });
    w.original_begin_route = false;
    CHECK_EQ(w.adopt_streamed_level(nullptr, {t.alice}), 1u);
    t.health(hp);
    w.set_bool(t.alice, "bUseDeathMaterial", material);
    w.set_bool(t.alice, "bInDeathRagdoll", false);
    w.set_byte(t.alice, "Physics", walking ? 1 : 0);
    w.set_bool(t.alice, "bCollideActors", collision);
    auto* camera = t.object("Engine.CameraAnim", fps ? "fps" : "walk");
    w.set_object(t.alice, "CurrentCameraAnim", camera);
    t.call(t.alice, revert ? "PlayRespawnEffect" : "PlayDeathEffect");
    const auto timer = names().make(revert ? "RevertDeathRagdoll" : "PlayDeathRagdoll");
    t.check_one_shot(t.alice, revert ? "RevertDeathRagdoll" : "PlayDeathRagdoll", 0.2f);
    w.tick(0.1f);
    CHECK_EQ(t.deaths + t.reverts, 0);
    w.tick(0.11f);
    CHECK(!w.is_timer_active(t.alice, timer, nullptr));
    w.tick(0.25f);
    CHECK_EQ(t.deaths, !revert && material ? 1 : 0);
    CHECK_EQ(t.reverts, revert && material ? 1 : 0);
    CHECK_EQ(w.get_byte(t.alice, "Physics"), walking ? 1 : 0);
    CHECK_EQ(t.health(), hp);
    CHECK(!w.get_bool(t.alice, "bInDeathRagdoll"));
    CHECK(w.get_object(t.alice, "CurrentCameraAnim") == camera);
    CHECK(w.get_bool(t.alice, "bCollideActors") == collision);
    CHECK(!w.ui().title_continue());
}

void effect(bool move_end, bool emitter, bool templated) {
    auto* lk = death_packages();
    if (!lk) return;
    Fixture t(*lk);
    auto& w = t.world;
    t.prepare_emitter(emitter, templated);
    t.spy_spawn_and_sound();
    t.health(-7);
    w.set_bool(t.alice, "bHidden", false);
    if (move_end) {
        // This fixture has no bound animation slot. Spy on the stop call,
        // keeping ASM_AliceDead.SpecialMoveEnded itself cooked.
        t.bind(t.alice, "StopConfigAnim", [](Vm& vm, Frame& f, Object*, uint8_t*) {
            const auto* type = static_cast<Struct*>(vm.linker().find("AliceGame.AliceGamePawn.AnimationParaConfig"));
            std::vector<uint8_t> scratch(size_t(type->props_size));
            vm.get_ref(f, scratch.data());
            vm.get_float(f);
            vm.get_bool(f);
            vm.get_bool(f);
            vm.get_bool(f);
            vm.finish(f);
            struct_destroy(type, scratch.data());
        });
        if (emitter) w.set_object(t.alice, "DeathParticleEmitter", t.emitter);
        auto* move = t.object("AliceGame.ASM_AliceDead");
        w.set_object(move, "PawnOwner", t.alice);
        t.call(move, "SpecialMoveEnded");
    } else {
        t.call(t.pc, "PlayDeadEffect");
    }
    CHECK_EQ(t.spawns, move_end ? 0 : 1);
    CHECK_EQ(t.health(), move_end && !templated ? 0 : -7);
    CHECK(w.get_bool(t.alice, "bHidden") == move_end);
    CHECK(t.played_sound == (move_end ? nullptr : w.get_object(t.alice, "DeathSound")));
    const auto delegate = t.delegate();
    if (!move_end && emitter && templated) {
        CHECK(delegate.object == t.pc);
        CHECK(delegate.function == names().make("OnDeathParticleFinished"));
        CHECK(t.played_template == w.get_object(t.alice, "DeathParticle"));
    } else {
        CHECK(delegate.function.none());
        CHECK(t.played_template == nullptr);
    }
}

void complete(bool has_hud) {
    auto* lk = death_packages();
    if (!lk) return;
    Fixture t(*lk);
    auto& w = t.world;
    t.health(-7);
    auto* mitv = t.object("Engine.MaterialInstanceTimeVarying");
    auto* materials = w.prop_of(t.mesh, "Materials");
    auto& rows = *reinterpret_cast<ScriptArray*>(t.mesh->props + materials->offset);
    array_resize(rows, 1, sizeof mitv);
    std::memcpy(rows.data, &mitv, sizeof mitv);
    t.bind(mitv, "ClearRenderingThreadParameterMaps", [](Vm& vm, Frame& f, Object*, uint8_t*) {
        vm.finish(f);
        ++Fixture::current->reset_calls;
    });
    w.set_object(t.game, "GFxHUDMenu", has_hud ? t.hud : nullptr);
    const auto calls = [] {
        uint64_t count = 0;
        for (const auto& [name, n] : gfx_stats().action_script)
            if (name.find("|_root.showDeath") != std::string::npos) count += n;
        return count;
    };
    const auto before = calls();
    t.call(t.pc, "OnDeathParticleFinished");
    CHECK_EQ(t.reset_calls, 1);
    CHECK_EQ(t.health(), 0);
    CHECK_EQ(calls() - before, has_hud ? 1u : 0u);
    CHECK(w.ui().focused() == (has_hud ? t.hud : nullptr));
    CHECK(w.ui().runtime().captures() == has_hud);
    CHECK(!w.ui().title_continue());
}

void confirm(bool controller, uint8_t level) {
    auto* lk = death_packages();
    if (!lk) return;
    Fixture t(*lk);
    auto& w = t.world;
    t.hud_controller = controller ? t.pc : nullptr;
    t.bind(t.hud, "GetAlicePlayerController", [](Vm& vm, Frame& f, Object*, uint8_t* r) {
        vm.finish(f);
        put_object(r, Fixture::current->hud_controller);
    });
    t.respawn_level(level);
    w.set_bool(t.pc, "bConfirmToRespawn", false);
    w.checkpoint_available = true;
    t.call(t.hud, "showDeath");
    CHECK(w.ui().focused() == t.hud);
    CHECK(w.ui().runtime().captures());
    CHECK(w.ui().runtime().key(UiEdge::Down, 13));
    CHECK(!w.ui().title_continue());
    CHECK(!w.get_bool(t.pc, "bConfirmToRespawn"));
    CHECK(w.ui().runtime().key(UiEdge::Up, 13));
    CHECK(w.ui().title_continue() == (controller && level != 2));
    CHECK(w.get_bool(t.pc, "bConfirmToRespawn") == (controller && level == 2));
    CHECK(w.ui().focused() == nullptr);
    CHECK(!w.ui().runtime().captures());
}

void effect_rows(bool skip_null) {
    auto* lk = death_packages();
    if (!lk) return;
    Fixture t(*lk);
    auto& w = t.world;
    w.set_vec(t.alice, "Location", {1, 2, 3});
    w.set_rot(t.alice, "Rotation", {4, 5, 6});
    const auto* prop = w.prop_of(t.alice, "DeathRagdollParticleArray");
    auto& array = *reinterpret_cast<ScriptArray*>(t.alice->props + prop->offset);
    const auto* inner = prop_inner(prop);
    const auto* st = prop_struct_type(inner);
    const auto stride = prop_element_stride(inner);
    const auto add = [&](Object* tmpl, Name socket = {}, Name bone = {}) {
        const int row = array.num;
        array_resize(array, row + 1, stride);
        auto* p = static_cast<uint8_t*>(array.data) + row * stride;
        write(p, member(st, "Particle"), tmpl);
        write(p, member(st, "Socket"), socket);
        write(p, member(st, "Bone"), bone);
    };
    array_resize(array, 0, stride);
    t.bind(t.mesh, "GetSocketWorldLocationAndRotation", [](Vm& vm, Frame& f, Object*, uint8_t* r) {
        CHECK(vm.get_name(f) == names().make("socket"));
        uint8_t pos_tmp[sizeof(Vec3)]{}, rot_tmp[sizeof(Rot3)]{};
        auto* pos = vm.get_ref(f, pos_tmp);
        auto* rot = vm.get_ref(f, rot_tmp);
        vm.get_int(f);
        vm.finish(f);
        const Vec3 loc{7, 8, 9};
        const Rot3 rotation{10, 11, 12};
        std::memcpy(pos, &loc, sizeof loc);
        std::memcpy(rot, &rotation, sizeof rotation);
        ++Fixture::current->socket_queries;
        put_bool(r, false);  // the cooked caller does not guard this result
    });
    t.bind(t.mesh, "GetBoneLocation", [](Vm& vm, Frame& f, Object*, uint8_t* r) {
        CHECK(vm.get_name(f) == names().make("bone"));
        vm.get_int(f);
        vm.finish(f);
        const Vec3 loc{13, 14, 15};
        std::memcpy(r, &loc, sizeof loc);
        ++Fixture::current->bone_queries;
    });
    t.bind(t.alice, "PlayParticle", [](Vm& vm, Frame& f, Object*, uint8_t*) {
        Fixture::Particle p{};
        vm.get_struct(f, &p.location, sizeof p.location);
        vm.get_struct(f, &p.rotation, sizeof p.rotation);
        p.type = vm.get_object(f);
        p.destroy = vm.get_bool(f);
        vm.get_object(f);
        vm.finish(f);
        Fixture::current->particles.push_back(p);
    });
    if (skip_null) add(nullptr, names().make("socket"));
    auto* first = t.object("Engine.ParticleSystem", skip_null ? "first" : "empty");
    add(first);
    auto* socket = t.object("Engine.ParticleSystem", "socket");
    auto* reuse = t.object("Engine.ParticleSystem", "reuse");
    auto* bone = t.object("Engine.ParticleSystem", "bone");
    if (!skip_null) {
        add(socket, names().make("socket"));
        add(reuse);
        add(bone, {}, names().make("bone"));
    }
    w.set_bool(t.alice, "bUseDeathMaterial", true);
    t.call(t.alice, "PlayDeathRagdoll");
    CHECK_EQ(t.socket_queries, skip_null ? 0 : 1);
    CHECK_EQ(t.bone_queries, skip_null ? 0 : 1);
    const std::vector<Fixture::Particle> expected = skip_null ?
        std::vector<Fixture::Particle>{{first, {1,2,3}, {4,5,6}, true}} :
        std::vector<Fixture::Particle>{{first, {1,2,3}, {4,5,6}, true},
            {socket, {7,8,9}, {10,11,12}, true}, {reuse, {7,8,9}, {10,11,12}, true},
            // Retail AliceGame.upk exports 4361/4366 encode this roll as one.
            {bone, {13,14,15}, {0,0,1}, true}};
    CHECK_EQ(t.particles.size(), expected.size());
    for (size_t i = 0; i < t.particles.size() && i < expected.size(); ++i) {
        auto& got = t.particles[i];
        auto& want = expected[i];
        CHECK(got.type == want.type);
        CHECK(std::memcmp(&got.location, &want.location, sizeof got.location) == 0);
        CHECK_EQ(got.rotation.pitch, want.rotation.pitch);
        CHECK_EQ(got.rotation.yaw, want.rotation.yaw);
        CHECK_EQ(got.rotation.roll, want.rotation.roll);
        CHECK(got.destroy);
    }
}

}  // namespace

TEST(tv0050_D01) { begin(-2, 0, 0.2f, true, false); }
TEST(tv0050_D02) { begin(0, 2, 0.2f, true, false); }
TEST(tv0050_D03) { begin(1, 0, 0.2f, false, true); }
TEST(tv0050_D04) { begin(1, 2, 0.2f, false, false); }
TEST(tv0050_D05) { begin(1, 1, 0.35f, false, false); }
TEST(tv0050_T01) { pawn_timer(false, true, -2, false, false, false); }
TEST(tv0050_T02) { pawn_timer(false, false, -2, false, false, false); }
TEST(tv0050_T03) { pawn_timer(false, true, 30, true, true, true); }
TEST(tv0050_T04) { pawn_timer(true, true, 30, true, false, true); }
TEST(tv0050_T05) { pawn_timer(true, false, 30, true, false, true); }
TEST(tv0050_P01) { effect(false, true, true); }
TEST(tv0050_P02) { effect(false, false, true); }
TEST(tv0050_P03) { effect(false, true, false); }
TEST(tv0050_P04) { effect(true, false, false); }
TEST(tv0050_P05) { effect(true, false, true); }
TEST(tv0050_P06) { effect(true, true, true); }
TEST(tv0050_H01) { complete(true); }
TEST(tv0050_H02) { complete(false); }
TEST(tv0050_R01) { confirm(true, 0); }
TEST(tv0050_R02) { confirm(true, 1); }
TEST(tv0050_R03) { confirm(true, 2); }
TEST(tv0050_R04) { confirm(false, 0); }
TEST(tv0050_F01) { effect_rows(false); }
TEST(tv0050_F02) { effect_rows(true); }

TEST(alice_death_material_clock_uses_cooked_rows) {
    auto* lk = death_packages();
    if (!lk) return;
    Fixture t(*lk);
    auto& w = t.world;
    auto* material = t.object("Engine.MaterialInstanceTimeVarying");
    auto* constant = t.object("Engine.MaterialInstanceConstant");
    auto* materials = w.prop_of(t.mesh, "Materials");
    auto& slots = *reinterpret_cast<ScriptArray*>(t.mesh->props + materials->offset);
    array_resize(slots, 2, sizeof material);
    Object* const entries[] = {material, constant};
    std::memcpy(slots.data, entries, sizeof entries);
    const auto set_effect = [&](const char* field, const char* parameter) {
        const auto* p = w.prop_of(t.alice, field);
        const auto* inner = prop_inner(p);
        const auto* type = prop_struct_type(inner);
        const auto stride = prop_element_stride(inner);
        auto& a = *reinterpret_cast<ScriptArray*>(t.alice->props + p->offset);
        array_resize(a, 2, stride);
        for (int32_t i = 0; i < a.num; ++i) {
            auto* row = static_cast<uint8_t*>(a.data) + i * stride;
            write(row, member(type, "MaterialID"), i);
            write(row, member(type, "ParameterName"), names().make(parameter));
        }
    };
    set_effect("DeathMaterialArray", "Death");
    set_effect("RespawnMaterialArray", "Respawn");
    const auto* scalar = w.prop_of(material, "ScalarParameterValues");
    const auto* inner = prop_inner(scalar);
    const auto* row_type = prop_struct_type(inner);
    const auto& clocks = *reinterpret_cast<ScriptArray*>(material->props + scalar->offset);
    const auto initial_clocks = clocks.num;
    w.set_bool(t.alice, "bUseDeathMaterial", true);
    w.tick(0.5f);
    t.call(t.alice, "PlayDeathRagdoll");
    w.tick(0.25f);
    t.call(t.alice, "RevertDeathRagdoll");
    CHECK_EQ(clocks.num, initial_clocks + 2);
    if (clocks.num != initial_clocks + 2) return;
    const auto check_clock = [&](int32_t idx, const char* name, float time) {
        const auto* row = static_cast<const uint8_t*>(clocks.data) +
            (initial_clocks + idx) * prop_element_stride(inner);
        CHECK(read<Name>(row, member(row_type, "ParameterName")) == names().make(name));
        CHECK_EQ(read<float>(row, member(row_type, "StartTime")), time);
    };
    check_clock(0, "Death", 0.5f);
    check_clock(1, "Respawn", 0.75f);
    t.call(t.alice, "PlayDeathRagdoll");
    CHECK_EQ(clocks.num, initial_clocks + 2);
    check_clock(0, "Death", 0.75f);
}

TEST(alice_death_native_binding_is_player_pawn_only) {
    auto* lk = death_packages();
    if (!lk) return;
    Fixture t(*lk);
    const auto name = names().make("PlayDeathRagdoll");
    const auto* alice = t.vm.find_function(t.alice, name);
    CHECK(alice && alice->path() == "AliceGame.AlicePawn.PlayDeathRagdoll");
    const auto alice_body = t.vm.native_of(alice);
    CHECK(alice_body != nullptr);
    for (const char* type : {"Engine.Pawn", "AliceGame.AliceGameKynapsePawn"}) {
        const auto* other = t.vm.find_function(t.object(type), name);
        CHECK(other && other->path() == std::string(type) + ".PlayDeathRagdoll");
        CHECK(t.vm.native_of(other) != alice_body);
    }
}
