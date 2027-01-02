// W1 first-fight path: the Kismet ops and natives the combat-tutorial spawn
// reaches (checkpoint save request, actor factory, FinishSequence outputs,
// Kynapse brain accessors, controller and component natives). Hand-built
// objects over the game's own classes; the persistent London level only
// provides a WorldInfo. Without the user's unpacked packages every case
// prints SKIP and passes.
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/audio_runtime.h"
#include "core/collision.h"
#include "core/instance.h"
#include "core/kismet.h"
#include "core/natives_engine.h"
#include "core/natives_kynapse.h"
#include "core/sphinx/fight.h"
#include "core/npc_notifies.h"
#include "core/native_retention.h"
#include "core/streaming.h"
#include "core/npc_projectile.h"
#include "core/mesh.h"
#include "core/projectile.h"
#include "core/package.h"
#include "core/props.h"
#include "core/streaming.h"
#include "core/vm.h"
#include "core/world.h"
#include <unistd.h>

#include "core/animtree.h"
#include "core/config.h"
#include "core/combat_radius.h"
#include "core/collision_instanced.h"
#include "core/collision_cook.h"
#include "core/level_collision.h"
#include "core/movement.h"
#include "core/level_collision.h"
#include "core/player.h"
#include "core/script.h"
#include "core/skelmesh.h"
#include "core/weapon_contact.h"
#include "vita/combat_visual.h"
#include "sphinx_test_support.h"
#include "test.h"
#include "suite_fixture.h"
#include "test_package_dir.h"

using namespace amr;

namespace {

const char* kDataDir = amrtest::package_data_dir();

bool data_available() {
    std::FILE* f = std::fopen((std::string(kDataDir) + "/AliceGame.upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool skip_if_no_data() {
    if (data_available()) return false;
    amrtest::skip("%s is not present", kDataDir);
    return true;
}

Property* prop(Object* o, const char* n) {
    return o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
}

template <typename T>
void put(Object* o, const char* n, const T& v) {
    if (Property* p = prop(o, n)) std::memcpy(o->props + p->offset, &v, sizeof v);
}

template <typename T>
T get(Object* o, const char* n) {
    T v{};
    if (Property* p = prop(o, n)) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

void put_bool(Object* o, const char* n, bool v) {
    if (Property* p = prop(o, n); p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}

bool get_bool(Object* o, const char* n) {
    Property* p = prop(o, n);
    return p && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}

void add_object(Object* o, const char* n, Object* v) {
    Property* p = prop(o, n);
    if (!p || p->pk != PropKind::Array) return;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    const int32_t at = a->num;
    array_resize(*a, at + 1, es);
    std::memcpy(static_cast<uint8_t*>(a->data) + size_t(at) * size_t(es), &v, sizeof v);
}

// One element of an op's InputLinks/OutputLinks/VariableLinks array, grown on
// demand, and a named member of it.
uint8_t* link(Object* op, const char* array, int index, Struct** s_out) {
    Property* p = prop(op, array);
    if (!p || p->pk != PropKind::Array) return nullptr;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    if (index >= arr->num) array_resize(*arr, index + 1, es);
    *s_out = prop_struct_type(inner);
    return static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
}

Property* member(Struct* s, const char* n) { return s ? s->find_prop(names().make(n)) : nullptr; }

void input(Object* op, int index, const char* desc, Object* entry = nullptr) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "InputLinks", index, &s);
    if (!e) return;
    if (Property* d = member(s, "LinkDesc")) str_set(*reinterpret_cast<ScriptArray*>(e + d->offset), desc);
    if (Property* l = member(s, "LinkedOp")) std::memcpy(e + l->offset, &entry, sizeof entry);
}

bool input_impulse(Object* op, int index) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "InputLinks", index, &s);
    Property* p = member(s, "bHasImpulse");
    return e && p && bool_get(p, e + p->offset);
}

void output(Object* op, int index, const char* desc, Object* target = nullptr, int target_input = 0,
            Object* linked_op = nullptr) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "OutputLinks", index, &s);
    if (!e) return;
    if (Property* d = member(s, "LinkDesc")) str_set(*reinterpret_cast<ScriptArray*>(e + d->offset), desc);
    if (Property* l = member(s, "LinkedOp")) std::memcpy(e + l->offset, &linked_op, sizeof linked_op);
    Property* lp = member(s, "Links");
    if (!lp || !target) return;
    Property* li = prop_inner(lp);
    Struct* ls = prop_struct_type(li);
    auto* links = reinterpret_cast<ScriptArray*>(e + lp->offset);
    array_resize(*links, 1, prop_element_stride(li));
    if (Property* op_p = member(ls, "LinkedOp")) std::memcpy(static_cast<uint8_t*>(links->data) + op_p->offset, &target, sizeof target);
    if (Property* idx_p = member(ls, "InputLinkIdx"))
        std::memcpy(static_cast<uint8_t*>(links->data) + idx_p->offset, &target_input, 4);
}

bool output_impulse(Object* op, int index) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "OutputLinks", index, &s);
    Property* p = member(s, "bHasImpulse");
    return e && p && bool_get(p, e + p->offset);
}

void variable(Object* op, int index, const char* desc, Object* var, bool writeable,
              const char* property_name = "") {
    Struct* s = nullptr;
    uint8_t* e = link(op, "VariableLinks", index, &s);
    if (!e) return;
    if (Property* d = member(s, "LinkDesc")) str_set(*reinterpret_cast<ScriptArray*>(e + d->offset), desc);
    if (Property* w = member(s, "bWriteable")) bool_set(w, e + w->offset, writeable);
    if (Property* pn = member(s, "PropertyName"); pn && *property_name) {
        Name n = names().make(property_name);
        std::memcpy(e + pn->offset, &n, sizeof n);
    }
    Property* lp = member(s, "LinkedVariables");
    if (!lp) return;
    auto* vars = reinterpret_cast<ScriptArray*>(e + lp->offset);
    array_resize(*vars, 1, prop_element_stride(prop_inner(lp)));
    std::memcpy(vars->data, &var, sizeof var);
}

struct Fixture {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    bool ok = false;

    bool load(std::unique_ptr<Package> level = {}, std::unique_ptr<Package> sublevel = {}) {
        if (!data_available()) return false;
        for (const char* n : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                              "AliceGame", "Chapter1_L1_P"}) {
            std::string err;
            auto p = Package::load_file(std::string(kDataDir) + "/" + n + ".upk", &err);
            if (!p) return false;
            lk.add_package(std::move(p));
        }
        if (level) lk.add_package(std::move(level));
        if (sublevel) lk.add_package(std::move(sublevel));
        lk.link();
        instantiate_all(lk, &inst);
        vm = std::make_unique<Vm>(lk);
        vm->register_core_natives();
        world = std::make_unique<World>(lk, *vm);
        world->register_natives();
        register_engine_actor_natives(*vm, *world);
        register_kynapse_natives(*vm, *world);
        std::string err;
        ok = world->adopt_levels({"Chapter1_L1_P"}, &err) && world->world_info();
        return ok;
    }

    Object* make(const char* cls, Object* outer, const char* name) {
        Class* c = lk.find_class(cls);
        return c ? vm->new_object(c, outer, names().make(name)) : nullptr;
    }

    bool logged(const std::string& text) const {
        for (const std::string& line : vm->log())
            if (line.find(text) != std::string::npos) return true;
        return false;
    }
};

Fixture& fixture() {
    auto& f = amrtest::suite_fixture<Fixture>();
    static bool once = false;
    if (!once) {
        once = true;
        f.load();
    }
    return f;
}

Fixture* ready() {
    if (skip_if_no_data()) return nullptr;
    Fixture& f = fixture();
    CHECK(f.ok);
    return f.ok ? &f : nullptr;
}

// Calls the native registered for `fn_name` on `self` with a parameter-buffer
// frame (the parameters in declaration order, as an event call passes them).
struct Args {
    std::vector<std::function<void(Property*, uint8_t*)>> in;
};

bool call(World& w, Object* self, const char* fn_name, const Args& args, uint8_t* ret_out = nullptr,
          size_t ret_size = 0,
          const std::function<void(Function*, const uint8_t*)>& read = {}) {
    (void)w;
    Vm& vm = *fixture().vm;
    Function* fn = vm.find_function(self, names().make(fn_name));
    NativeFn nf = fn ? vm.native_of(fn) : nullptr;
    if (!nf) return false;
    std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
    size_t i = 0;
    for (Property* pr : fn->own_props) {
        if (!(pr->prop_flags & CPF_Parm) || (pr->prop_flags & CPF_ReturnParm)) continue;
        if (i < args.in.size()) args.in[i](pr, parms.data() + pr->offset);
        ++i;
    }
    Frame f;
    f.node = fn;
    f.object = self;
    f.locals = parms.data();
    f.parm_buffer = true;
    uint8_t* ret = fn->return_prop ? parms.data() + fn->return_prop->offset : nullptr;
    try {
        nf(vm, f, self, ret);
    } catch (const VmError&) {
        struct_destroy(fn, parms.data());
        return false;
    }
    if (ret_out && ret) std::memcpy(ret_out, ret, ret_size);
    if (read) read(fn, parms.data());
    struct_destroy(fn, parms.data());
    return true;
}

std::function<void(Property*, uint8_t*)> arg_int(int32_t v) {
    return [v](Property*, uint8_t* at) { std::memcpy(at, &v, 4); };
}
std::function<void(Property*, uint8_t*)> arg_bool(bool v) {
    return [v](Property* p, uint8_t* at) { bool_set(p, at, v); };
}
std::function<void(Property*, uint8_t*)> arg_float(float v) {
    return [v](Property*, uint8_t* at) { std::memcpy(at, &v, 4); };
}
std::function<void(Property*, uint8_t*)> arg_object(Object* v) {
    return [v](Property*, uint8_t* at) { std::memcpy(at, &v, sizeof v); };
}
std::function<void(Property*, uint8_t*)> arg_vec(Vec3 v) {
    return [v](Property*, uint8_t* at) { std::memcpy(at, &v, sizeof v); };
}

}  // namespace

// SeqAct_Checkpoint.Activated branches on InputLinks[0].bHasImpulse (save) and
// InputLinks[1].bHasImpulse (load): the impulse is visible during Activated
// and cleared afterwards, and only the Save input reaches the save native.
// Update returns true to keep waiting; with the engine's pending action at
// Checkpoint_Default the node completes once world time passes its
// ActivationTime, and Deactivated raises Finished.
TEST(w1_checkpoint_save_input_and_latent_completion) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* game = f->make("AliceGame.AliceGameInfo", nullptr, "TestGameInfo");
    Object* engine = w.game_engine();
    CHECK(game && engine);
    if (!game || !engine) return;
    w.set_object(w.world_info(), "Game", game);
    w.set_byte(engine, "PendingCheckpointAction", 0);
    w.set_float(w.world_info(), "TimeSeconds", 10.f);
    auto build = [&](const char* seq_name) {
        Object* seq = f->make("Engine.Sequence", nullptr, seq_name);
        Object* cp = f->make("AliceGame.SeqAct_Checkpoint", seq, "Checkpoint");
        add_object(seq, "SequenceObjects", cp);
        input(cp, 0, "Save");
        input(cp, 1, "Load");
        output(cp, 0, "Out");
        output(cp, 1, "Finished");
        return std::make_pair(seq, cp);
    };

    auto [seq, cp] = build("CheckpointLoadSeq");
    Kismet k(f->lk, *f->vm, w);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(cp, 1));  // Load: the cooked LoadCheckpoint is empty
    CHECK(output_impulse(cp, 0));
    CHECK(!input_impulse(cp, 1));
    CHECK(!f->logged("SavePersistentSaveDataAndCheckPoint"));
    CHECK_NEAR(get<float>(cp, "ActivationTime"), 10.f, 1e-6f);

    auto [seq2, cp2] = build("CheckpointSaveSeq");
    Kismet k2(f->lk, *f->vm, w);
    CHECK(k2.adopt_sequence(seq2, nullptr));
    CHECK(k2.activate_input(cp2, 0));  // Save -> SavePersistentSaveDataAndCheckPoint
    CHECK(f->logged("SavePersistentSaveDataAndCheckPoint: save writing is not implemented"));
    CHECK_EQ(int(w.get_byte(engine, "PendingCheckpointAction")), 0);
    CHECK(output_impulse(cp2, 0));
    CHECK(!input_impulse(cp2, 0));
    CHECK_EQ(int(k2.latent_count()), 1);
    k2.tick(1.f / 30.f);  // first update: world time has not advanced, keep waiting
    k2.tick(1.f / 30.f);
    CHECK_EQ(int(k2.latent_count()), 1);
    CHECK(!output_impulse(cp2, 1));
    // No local player controller here, so Update reads the pending action
    // through None (Checkpoint_Default); the run log covers the real engine.
    w.set_float(w.world_info(), "TimeSeconds", 10.5f);
    k2.tick(1.f / 30.f);
    CHECK_EQ(int(k2.latent_count()), 0);
    CHECK(output_impulse(cp2, 1));  // Deactivated raised Finished
    w.set_object(w.world_info(), "Game", nullptr);
}

// A nested sequence's outputs do not fire on activation; SeqAct_FinishSequence
// fires the parent output whose LinkedOp it is, and the parent routes it.
TEST(w1_nested_sequence_output_fires_through_finish_sequence) {
    Fixture* f = ready();
    if (!f) return;
    Object* root = f->make("Engine.Sequence", nullptr, "FinishRoot");
    Object* nested = f->make("Engine.Sequence", root, "FinishNested");
    Object* entry = f->make("Engine.SeqEvent_SequenceActivated", nested, "Entry");
    Object* finish = f->make("Engine.SeqAct_FinishSequence", nested, "Finish");
    Object* after = f->make("Engine.SeqAct_SetBool", root, "After");
    Object* value = f->make("Engine.SeqVar_Bool", root, "AfterValue");
    CHECK(root && nested && entry && finish && after && value);
    if (!root || !nested || !entry || !finish || !after || !value) return;
    add_object(root, "SequenceObjects", nested);
    add_object(root, "SequenceObjects", after);
    add_object(root, "SequenceObjects", value);
    add_object(nested, "SequenceObjects", entry);
    add_object(nested, "SequenceObjects", finish);
    put(nested, "ParentSequence", root);
    put(entry, "ParentSequence", nested);
    put_bool(entry, "bEnabled", true);
    put_bool(after, "DefaultValue", true);
    input(nested, 0, "Start", entry);
    output(nested, 0, "Done", after, 0, finish);
    input(after, 0, "In");
    variable(after, 0, "Target", value, true);
    input(finish, 0, "In");

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(root, nullptr));
    CHECK(k.activate_input(nested, 0));
    CHECK(!output_impulse(nested, 0));
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK_EQ(get<int32_t>(value, "bValue"), 0);
    CHECK(k.activate_input(finish, 0));
    CHECK(output_impulse(nested, 0));
    k.tick(1.f / 30.f);
    CHECK(get<int32_t>(value, "bValue") != 0);
}

// USeqAct_FinishSequence only fires the parent output; the nested sequence
// keeps updating, so an action inside it that fires later still routes its
// output (the regular grunt spawner's ConfigSphinxAgent runs after "NPC
// Spawned").
TEST(w1_finish_sequence_keeps_the_nested_sequence_running) {
    Fixture* f = ready();
    if (!f) return;
    Object* root = f->make("Engine.Sequence", nullptr, "KeepRoot");
    Object* nested = f->make("Engine.Sequence", root, "KeepNested");
    Object* entry = f->make("Engine.SeqEvent_SequenceActivated", nested, "KeepEntry");
    Object* finish = f->make("Engine.SeqAct_FinishSequence", nested, "KeepFinish");
    Object* later = f->make("Engine.SeqAct_SetBool", nested, "KeepLater");
    Object* next = f->make("Engine.SeqAct_SetBool", nested, "KeepNext");
    Object* value = f->make("Engine.SeqVar_Bool", nested, "KeepValue");
    Object* outside = f->make("Engine.SeqAct_SetBool", root, "KeepOutside");
    Object* outside_value = f->make("Engine.SeqVar_Bool", root, "KeepOutsideValue");
    CHECK(root && nested && entry && finish && later && next && value && outside && outside_value);
    if (!root || !nested || !entry || !finish || !later || !next || !value || !outside || !outside_value) return;
    add_object(root, "SequenceObjects", nested);
    add_object(root, "SequenceObjects", outside);
    add_object(root, "SequenceObjects", outside_value);
    for (Object* o : {entry, finish, later, next, value}) {
        add_object(nested, "SequenceObjects", o);
        put(o, "ParentSequence", nested);
    }
    put(nested, "ParentSequence", root);
    put_bool(entry, "bEnabled", true);
    put_bool(next, "DefaultValue", true);
    put_bool(outside, "DefaultValue", true);
    input(nested, 0, "Start", entry);
    output(nested, 0, "Done", outside, 0, finish);
    input(outside, 0, "In");
    variable(outside, 0, "Target", outside_value, true);
    input(finish, 0, "In");
    input(later, 0, "In");
    output(later, 0, "Out", next, 0);
    input(next, 0, "In");
    variable(next, 0, "Target", value, true);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(root, nullptr));
    CHECK(k.activate_input(nested, 0));
    k.tick(1.f / 30.f);
    CHECK(k.activate_input(finish, 0));
    k.tick(1.f / 30.f);
    CHECK(get<int32_t>(outside_value, "bValue") != 0);
    CHECK(k.activate_input(later, 0));
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK(get<int32_t>(value, "bValue") != 0);
}

// SeqAct_ActorFactory with AliceActorFactoryArchetypeAI: spawn from the
// archetype at the spawn point on the first update, the CDO's controller
// possesses the pawn, "Spawned" receives it, output 0 fires and the action
// finishes after SpawnCount actors.
TEST(w1_actor_factory_spawns_the_archetype_and_possesses) {
    Fixture* f = ready();
    if (!f) return;
    Class* factory_cls = f->lk.find_class("AliceGame.AliceActorFactoryArchetypeAI");
    CHECK(factory_cls && factory_cls->cdo);
    if (!factory_cls || !factory_cls->cdo) return;
    Object* cdo_ctrl = get<Object*>(factory_cls->cdo, "ControllerClass");
    CHECK(cdo_ctrl && cdo_ctrl->path() == "AliceGame.AliceGameKynapseAIController");

    Object* seq = f->make("Engine.Sequence", nullptr, "FactorySeq");
    Object* fa = f->make("Engine.SeqAct_ActorFactory", seq, "Factory");
    Object* factory = f->make("AliceGame.AliceActorFactoryArchetypeAI", fa, "AIFactory");
    Object* arch = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestGruntArchetype");
    Object* point = f->make("Engine.PathNode", nullptr, "TestSpawnPoint");
    Object* point_var = f->make("Engine.SeqVar_Object", seq, "PointVar");
    Object* spawned_var = f->make("Engine.SeqVar_Object", seq, "SpawnedVar");
    Object* next = f->make("Engine.SeqAct_SetBool", seq, "AfterSpawn");
    Object* next_value = f->make("Engine.SeqVar_Bool", seq, "AfterSpawnValue");
    CHECK(seq && fa && factory && arch && point && point_var && spawned_var && next && next_value);
    if (!seq || !fa || !factory || !arch || !point || !point_var || !spawned_var || !next ||
        !next_value)
        return;
    for (Object* o : {fa, point_var, spawned_var, next, next_value})
        add_object(seq, "SequenceObjects", o);
    put(fa, "Factory", factory);
    put(factory, "ArchetypePawn", arch);
    put<int32_t>(arch, "Health", 25);
    put_bool(arch, "bHidden", true);
    f->world->set_vec(point, "Location", Vec3{100.f, 200.f, 300.f});
    f->world->set_rot(point, "Rotation", Rot3{0, -64, 0});
    put(point_var, "ObjValue", point);
    put_bool(next, "DefaultValue", true);
    input(fa, 0, "Spawn Actor");
    input(fa, 1, "Enable");
    input(fa, 2, "Disable");
    input(fa, 3, "Toggle");
    output(fa, 0, "Finished", next, 0);
    output(fa, 1, "Aborted");
    variable(fa, 0, "Spawn Point", point_var, false, "SpawnPoints");
    variable(fa, 1, "Spawned", spawned_var, true);
    input(next, 0, "In");
    variable(next, 0, "Target", next_value, true);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(fa, 0));
    CHECK(get_bool(fa, "bIsSpawning"));
    CHECK(k.spawned().empty());  // the first update is the next frame
    k.tick(1.f / 30.f);
    CHECK_EQ(int(k.spawned().size()), 1);
    if (k.spawned().empty()) return;
    Object* pawn = k.spawned()[0].pawn;
    Object* ctrl = k.spawned()[0].controller;
    CHECK(pawn && pawn->cls == arch->cls && pawn->archetype == arch);
    CHECK(ctrl && ctrl->cls->path() == "AliceGame.AliceGameKynapseAIController");
    if (!pawn || !ctrl) return;
    const Vec3 loc = f->world->get_vec(pawn, "Location");
    CHECK_NEAR(loc.x, 100.f, 0.001f);
    CHECK_NEAR(loc.y, 200.f, 0.001f);
    CHECK_NEAR(loc.z, 300.f, 0.001f);
    CHECK_EQ(f->world->get_rot(pawn, "Rotation").yaw, -64);
    CHECK_EQ(get<int32_t>(pawn, "Health"), 25);
    CHECK(get_bool(pawn, "bHidden"));
    CHECK(get_bool(pawn, "bKillDuringLevelTransition"));
    CHECK(f->world->get_object(pawn, "Controller") == ctrl);
    CHECK(f->world->get_object(ctrl, "Pawn") == pawn);
    CHECK(get<Object*>(spawned_var, "ObjValue") == pawn);
    CHECK_EQ(get<int32_t>(fa, "SpawnedCount"), 1);
    CHECK_EQ(int(k.latent_count()), 0);  // SpawnCount 1 reached: finished
    k.tick(1.f / 30.f);
    CHECK(get<int32_t>(next_value, "bValue") != 0);  // "Finished" reached the next op
    CHECK(!output_impulse(fa, 1));                   // "Aborted" never fires

    // Disable (input 2), then Spawn Actor: the update finishes without a spawn.
    CHECK(k.activate_input(fa, 2));
    CHECK(!get_bool(fa, "bEnabled"));
    CHECK(k.activate_input(fa, 0));
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK_EQ(int(k.spawned().size()), 1);
    CHECK_EQ(int(k.latent_count()), 0);
    CHECK(k.activate_input(fa, 3));  // Toggle back on
    CHECK(get_bool(fa, "bEnabled"));
    k.remove_level({ctrl});
    CHECK_EQ(k.spawned().size(), 1u);
    if (!k.spawned().empty()) CHECK(k.spawned()[0].controller == nullptr);
    k.remove_level({pawn});
    CHECK(k.spawned_report(10).empty());
    f->world->destroy(pawn);
    f->world->destroy(ctrl);
}

// A factory class other than AliceActorFactoryArchetypeAI creates nothing and
// is logged; the action keeps retrying as UE3's UpdateOp does.
TEST(w1_actor_factory_other_factory_spawns_nothing) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "OtherFactorySeq");
    Object* fa = f->make("Engine.SeqAct_ActorFactory", seq, "OtherFactory");
    Object* factory = f->make("Engine.ActorFactoryAI", fa, "PlainAIFactory");
    Object* point = f->make("Engine.PathNode", nullptr, "OtherSpawnPoint");
    Object* point_var = f->make("Engine.SeqVar_Object", seq, "OtherPointVar");
    CHECK(seq && fa && factory && point && point_var);
    if (!seq || !fa || !factory || !point || !point_var) return;
    add_object(seq, "SequenceObjects", fa);
    add_object(seq, "SequenceObjects", point_var);
    put(fa, "Factory", factory);
    put(point_var, "ObjValue", point);
    input(fa, 0, "Spawn Actor");
    output(fa, 0, "Finished");
    variable(fa, 0, "Spawn Point", point_var, false, "SpawnPoints");

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(fa, 0));
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK(k.spawned().empty());
    CHECK_EQ(int(k.latent_count()), 1);
    CHECK(!output_impulse(fa, 0));
    bool logged = false;
    for (const std::string& line : k.log())
        if (line.find("Engine.ActorFactoryAI is not implemented") != std::string::npos) logged = true;
    CHECK(logged);
}

// TV-0001 state-access cases: the missing-association paths (no associated
// actor, no cached entity, entity without brain, incompatible brain) return -1
// and change nothing; a cached entity with a compatible brain is read and
// written as is.
TEST(w1_kynapse_brain_state_follows_tv0001) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* ctrl = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestKynapseCtrl");
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestKynapsePawn");
    CHECK(ctrl && pawn);
    if (!ctrl || !pawn) return;
    auto get_state = [&]() {
        int32_t v = 12345;
        CHECK(call(w, ctrl, "GetBrainState", {}, reinterpret_cast<uint8_t*>(&v), 4));
        return v;
    };
    kynapse_clear_entity(ctrl);
    put<Object*>(ctrl, "Pawn", nullptr);
    kynapse_cache_entity(ctrl, KynapseEntity{true, KynapseBrain{true, 42, false}});
    CHECK_EQ(get_state(), -1);  // no associated actor
    put(ctrl, "Pawn", pawn);
    kynapse_clear_entity(ctrl);
    CHECK_EQ(get_state(), -1);  // no cached entity
    kynapse_cache_entity(ctrl, KynapseEntity{false, KynapseBrain{true, 42, false}});
    CHECK_EQ(get_state(), -1);  // entity without a brain
    kynapse_cache_entity(ctrl, KynapseEntity{true, KynapseBrain{false, 42, false}});
    CHECK_EQ(get_state(), -1);  // incompatible brain type
    CHECK(call(w, ctrl, "SetBrainState", {{arg_int(11)}}));
    CHECK_EQ(kynapse_entity(ctrl)->brain.state, 42);
    CHECK(call(w, ctrl, "ActivateKynapseBrain", {{arg_bool(true)}}));
    CHECK(!kynapse_entity(ctrl)->brain.active);

    kynapse_cache_entity(ctrl, KynapseEntity{true, KynapseBrain{true, 42, false}});
    CHECK_EQ(get_state(), 42);
    CHECK(call(w, ctrl, "SetBrainState", {{arg_int(-17)}}));
    CHECK_EQ(kynapse_entity(ctrl)->brain.state, -17);
    CHECK_EQ(get_state(), -17);
    CHECK(call(w, ctrl, "ActivateKynapseBrain", {{arg_bool(true)}}));
    CHECK(kynapse_entity(ctrl)->brain.active);
    CHECK(call(w, ctrl, "ActivateKynapseBrain", {{arg_bool(false)}}));
    CHECK(!kynapse_entity(ctrl)->brain.active);
    kynapse_clear_entity(ctrl);
    CHECK_EQ(get_state(), -1);
}

TEST(w1_tv0021_damage_notifications_preserve_health_on_missing_brain_and_alice_receiver) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* npc = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "NotifyDamageNpc");
    Object* npc_controller = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "NotifyDamageAi");
    Object* alice = f->make("AliceGame.AlicePawn", nullptr, "NotifyDamageAlice");
    Object* player_controller = f->make("AliceGame.AlicePlayerController", nullptr, "NotifyDamagePlayer");
    Object* vorpal = f->lk.find_class("AliceGame.DmgType_VorpalBlade_Melee");
    Object* blunt = f->lk.find_class("AliceGame.DmgType_General_Melee_Blunt1");
    CHECK(npc && npc_controller && alice && player_controller && vorpal && blunt);
    if (!npc || !npc_controller || !alice || !player_controller || !vorpal || !blunt) return;
    put(npc_controller, "Pawn", npc);
    put(player_controller, "Pawn", alice);
    put(npc, "Health", int32_t{25});
    put(alice, "Health", int32_t{64});
    put(npc, "CurrentDmgStrength", uint8_t{3});
    CHECK(!kynapse_controller_brain(world, npc_controller));
    CHECK(call(world, npc_controller, "KynapseTakeDamager", {{arg_object(player_controller), arg_vec({1,2,3}),
        arg_int(12), arg_object(vorpal), arg_vec({4,5,6})}}));
    CHECK_EQ(get<int32_t>(npc, "Health"), 25);
    CHECK(!kynapse_controller_brain(world, npc_controller));

    CHECK(call(world, player_controller, "KynapseTakeDamager", {{arg_object(npc_controller), arg_vec({4,5,6}),
        arg_int(17), arg_object(blunt), arg_vec({1,2,3})}}));
    CHECK_EQ(get<int32_t>(alice, "Health"), 64);
    CHECK(!kynapse_controller_brain(world, player_controller));
}

TEST(w1_damage_notifications_use_brain_state_typed_events_and_world_blindness) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestDamageNoticePawn");
    Object* boundary = f->make("Engine.SeqEvent_Death", nullptr, "TestDamageNoticeUnrelated");
    Object* damage = f->make("Engine.SeqEvent_AITakeDamage", nullptr, "TestDamageNoticeEvent");
    CHECK(pawn && boundary && damage);
    if (!pawn || !boundary || !damage) return;
    Object* info = world.world_info();
    const bool saved_blindness = world.get_bool(info, "bNPCBlindOn");
    const bool saved_god_mode = world.get_bool(info, "bNPCGodModeOn");
    world.set_bool(info, "bNPCBlindOn", false);
    CHECK(!kynapse_damage_notification_allowed(world, pawn, 3));
    add_object(pawn, "GeneratedEvents", nullptr);
    add_object(pawn, "GeneratedEvents", boundary);
    CHECK(!kynapse_damage_notification_allowed(world, pawn, 3));
    CHECK(kynapse_damage_notification_allowed(world, pawn, 2));

    add_object(pawn, "GeneratedEvents", damage);
    world.set_bool(info, "bNPCGodModeOn", true);
    CHECK(kynapse_damage_notification_allowed(world, pawn, 3));
    CHECK(kynapse_damage_notification_allowed(world, pawn, 2));
    world.set_bool(info, "bNPCGodModeOn", false);
    world.set_bool(info, "bNPCBlindOn", true);
    CHECK(!kynapse_damage_notification_allowed(world, pawn, 3));
    CHECK(!kynapse_damage_notification_allowed(world, pawn, 2));
    world.set_bool(info, "bNPCBlindOn", saved_blindness);
    world.set_bool(info, "bNPCGodModeOn", saved_god_mode);
}

TEST(w1_notify_kismet_control_changes_only_brain_states_two_and_three) {
    Fixture* f = ready();
    if (!f) return;
    Object* ctrl = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestKismetCtrl");
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestKismetPawn");
    Object* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TestKismetMesh");
    CHECK(ctrl && pawn && mesh);
    if (!ctrl || !pawn || !mesh) return;
    put(pawn, "Mesh", mesh);
    put(ctrl, "Pawn", pawn);
    CHECK(call(*f->world, ctrl, "NotifyKismetControll", {{arg_bool(true)}}));
    for (int initial : {1, 2, 3, 6}) {
        for (bool set : {false, true}) {
            kynapse_cache_entity(ctrl, KynapseEntity{true, KynapseBrain{true, initial, false}});
            put(mesh, "RootMotionMode", uint8_t(2));
            CHECK(call(*f->world, ctrl, "NotifyKismetControll", {{arg_bool(set)}}));
            CHECK_EQ(kynapse_entity(ctrl)->brain.state,
                     initial == 2 || initial == 3 ? (set ? 3 : 2) : initial);
            CHECK_EQ(int(get<uint8_t>(mesh, "RootMotionMode")),
                     (initial == 2 || initial == 3) && !set ? 0 : 2);
        }
    }
    kynapse_clear_entity(ctrl);
}

TEST(w1_melee_queue_preserves_one_frame_contact_after_same_tick_close) {
    Fixture* f = ready();
    if (!f) return;
    Object* weapon = f->make("AliceGame.NPCWeapon_General_Melee_Blunt1", nullptr, "TestMeleeWeapon");
    CHECK(weapon);
    if (!weapon) return;
    World& world = *f->world;
    auto activate = [&] {
        CHECK(call(world, weapon, "SendActiveMeleeAttackMessage", {{
            [](Property* p, uint8_t* at) {
                Struct* message = prop_struct_type(p);
                Property* targets = member(message, "bNPCWeaponCanAttackOtherNPC");
                Property* damage = member(message, "AttackDamage");
                CHECK(targets && damage);
                if (!targets || !damage) return;
                bool_set(targets, at + targets->offset, true);
                const float value = 8.f;
                std::memcpy(at + damage->offset, &value, sizeof value);
            }
        }}));
    };
    activate();
    weapon_melee_tick(world, weapon);
    CHECK(get_bool(weapon, "bMeleeAttackCollisionTestActive"));
    CHECK(world.melee_activation(weapon).allow_npc_targets);

    activate();
    CHECK(call(world, weapon, "SendDeactiveMeleeAttackMessage", {{arg_float(52.f)}}));
    CHECK(get_bool(weapon, "bMeleeAttackCollisionTestActive"));
    CHECK(world.melee_activation(weapon).allow_npc_targets);
    CHECK(call(world, weapon, "SendKeyPoseMeleeAttackCollisionMessage", {{arg_float(0.f)}}));
    Struct* message = nullptr;
    const uint8_t* close = link(weapon, "MeleeAttackMessageArray", 1, &message);
    CHECK_EQ(get<ScriptArray>(weapon, "MeleeAttackMessageArray").num, 3);
    const Property* close_type = member(message, "MeleeAttackMsg");
    const Property* close_time = member(message, "MsgTime");
    CHECK(close && close_type && close_time);
    if (!close || !close_type || !close_time) return;
    CHECK_EQ(close[close_type->offset], 2);
    float time = 0.f;
    std::memcpy(&time, close + close_time->offset, sizeof time);
    CHECK_EQ(time, 52.f);

    weapon_melee_tick(world, weapon);
    CHECK(!get_bool(weapon, "bMeleeAttackCollisionTestActive"));
    CHECK(get_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame"));
    CHECK(!world.melee_activation(weapon).allow_npc_targets);
    CHECK_EQ(world.melee_activation(weapon).override_damage, 8.f);
    CHECK_EQ(get<ScriptArray>(weapon, "MeleeAttackMessageArray").num, 0);
    weapon_melee_tick(world, weapon);
    CHECK(!get_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame"));
}

TEST(w1_combo_blend_special_move_uses_exclusive_enum_delimiters) {
    Fixture* f = ready();
    if (!f) return;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "TestComboBlend");
    CHECK(pawn);
    if (!pawn) return;
    for (uint8_t move : {0, 12, 13, 14, 15, 16, 17, 31, 255}) {
        put(pawn, "SpecialMove", move);
        for (bool ending : {false, true}) {
            put_bool(pawn, "bEndingSpecialMove", ending);
            uint32_t result = 0;
            CHECK(call(*f->world, pawn, "IsDoingComboBlendSpecialMove", {},
                       reinterpret_cast<uint8_t*>(&result), sizeof result));
            CHECK_EQ(result != 0, move >= 13 && move <= 16);
        }
    }
}

TEST(w1_doing_special_move_compares_the_byte_and_checks_ending) {
    Fixture* f = ready();
    if (!f) return;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "TestSpecialMove");
    CHECK(pawn);
    if (!pawn) return;
    for (uint8_t current : {uint8_t(0), uint8_t(13), uint8_t(255)}) {
        put(pawn, "SpecialMove", current);
        for (bool ending : {false, true}) {
            put_bool(pawn, "bEndingSpecialMove", ending);
            for (uint8_t requested : {uint8_t(0), uint8_t(13), uint8_t(255)}) {
                uint32_t result = 0;
                CHECK(call(*f->world, pawn, "IsDoingSpecialMove", {{
                    [requested](Property*, uint8_t* at) { *at = requested; }
                }}, reinterpret_cast<uint8_t*>(&result), sizeof result));
                CHECK_EQ(result != 0, !ending && current == requested);
            }
        }
    }
}

// The latent Kynapse commands are not implemented: they consume their
// arguments, return false, write no latent state and log once.
TEST(w1_kynapse_latent_commands_return_false) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* ctrl = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestLatentCtrl");
    Object* target = f->make("Engine.PathNode", nullptr, "TestLatentTarget");
    CHECK(ctrl && target);
    if (!ctrl || !target) return;
    put_bool(ctrl, "newLatentAction", false);
    struct Case {
        const char* fn;
        Args args;
    };
    const Case cases[] = {
        {"KynapseGoTo", {{arg_vec(Vec3{2.f, 4.f, 8.f})}}},
        {"KynapseWander", {{arg_float(2.5f)}}},
        {"KynapseFlee", {{arg_float(2.5f)}}},
        {"KynapseHide", {{arg_float(2.5f)}}},
        {"KynapseShoot", {{arg_object(target), arg_float(2.5f)}}},
        {"KynapseFollow", {{arg_object(target), arg_float(2.5f)}}},
    };
    for (const Case& c : cases) {
        uint32_t ret = 7;
        CHECK(call(w, ctrl, c.fn, c.args, reinterpret_cast<uint8_t*>(&ret), 4));
        CHECK_EQ(ret, 0u);
        CHECK(f->logged(std::string("Kynapse.KynapseAIController.") + c.fn));
    }
    CHECK(!get_bool(ctrl, "newLatentAction"));
    CHECK(get<Object*>(ctrl, "latentTarget") == nullptr);
    CHECK_EQ(get<float>(ctrl, "latentDuration"), 0.f);
}

TEST(w1_custom_npc_reuses_the_body_and_owns_decoration_components) {
    Fixture* f = ready();
    if (!f) return;
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestCustomNpc");
    Object* body = f->make("Engine.SkeletalMeshComponent", pawn, "Body");
    Object* body_asset = f->make("Engine.SkeletalMesh", nullptr, "BodyAsset");
    Object* decoration_asset = f->make("Engine.SkeletalMesh", nullptr, "DecorationAsset");
    CHECK(pawn && body && body_asset && decoration_asset);
    if (!pawn || !body || !body_asset || !decoration_asset) return;
    put(pawn, "Mesh", body);

    Property* selected_component = nullptr;
    Property* selected_index = nullptr;
    for (int i = 0; i < 2; ++i) {
        Struct* type = nullptr;
        uint8_t* row = link(pawn, "NPCAttachmentComponentsArray", i, &type);
        CHECK(row && type);
        if (!row || !type) return;
        auto put_field = [&](const char* name, auto value) {
            std::memcpy(row + member(type, name)->offset, &value, sizeof value);
        };
        put_field("ComponentChance", int32_t(100));
        put_field("ExclusiveArrayIndex", int32_t(-1));
        put_field("NPCAttachmentComponentType", uint8_t(i == 0 ? 1 : 0));
        put_field("ScaleValue", i == 0 ? .75f : 1.f);
        Property* choices = member(type, "ComponentSkeletalMeshArray");
        auto& candidates = *reinterpret_cast<ScriptArray*>(row + choices->offset);
        Property* inner = prop_inner(choices);
        array_resize(candidates, 1, prop_element_stride(inner));
        Object* asset = i == 0 ? body_asset : decoration_asset;
        Property* skeletal_mesh = member(prop_struct_type(inner), "ComponentSkeletalMesh");
        std::memcpy(static_cast<uint8_t*>(candidates.data) + skeletal_mesh->offset,
                    &asset, sizeof asset);
        selected_component = member(type, "CurrentAttachmentMeshComponent");
        selected_index = member(type, "CurrentAttachmentMeshComponentIndex");
    }

    CHECK(call(*f->world, pawn, "CustomNPC", {}));
    for (int i = 0; i < 2; ++i) {
        Struct* type = nullptr;
        uint8_t* row = link(pawn, "NPCAttachmentComponentsArray", i, &type);
        Object* component = nullptr;
        int32_t index = -1;
        std::memcpy(&component, row + selected_component->offset, sizeof component);
        std::memcpy(&index, row + selected_index->offset, sizeof index);
        CHECK_EQ(index, 0);
        CHECK(component);
        if (!component) continue;
        if (i == 0) {
            CHECK(component == body);
            CHECK(get<Object*>(component, "SkeletalMesh") == body_asset);
            CHECK_EQ(get<float>(component, "Scale"), .75f);
            CHECK(get_bool(component, "bHasPhysicsAssetInstance"));
        } else {
            CHECK(component->outer == pawn);
            CHECK(get<Object*>(component, "SkeletalMesh") == decoration_asset);
            CHECK(get<Object*>(component, "ParentAnimComponent") == body);
        }
    }
}

// Controller.SetFocalPoint stores the world position without a movable base
// and clears it for a zero vector; Pawn.IsHumanControlled is true only for a
// PlayerController; PrimitiveComponent.SetScale3D writes Scale3D.
TEST(w1_controller_and_component_natives) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* ai = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestFocalCtrl");
    Object* pc = f->make("Engine.PlayerController", nullptr, "TestFocalPC");
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestFocalPawn");
    Object* comp = f->make("Engine.StaticMeshComponent", nullptr, "TestScaleComp");
    CHECK(ai && pc && pawn && comp);
    if (!ai || !pc || !pawn || !comp) return;
    Property* focal = prop(ai, "FocalPosition");
    Struct* bp = focal ? prop_struct_type(focal) : nullptr;
    Property* pos = member(bp, "Position");
    Property* base = member(bp, "Base");
    CHECK(focal && pos && base);
    if (!focal || !pos || !base) return;
    put(ai, "Pawn", pawn);
    CHECK(call(w, ai, "SetFocalPoint", {{arg_vec(Vec3{10.f, 20.f, 30.f}), arg_bool(true)}}));
    Vec3 v{};
    std::memcpy(&v, ai->props + focal->offset + pos->offset, sizeof v);
    Object* b = reinterpret_cast<Object*>(1);
    std::memcpy(&b, ai->props + focal->offset + base->offset, sizeof b);
    CHECK_NEAR(v.x, 10.f, 1e-4f);
    CHECK_NEAR(v.y, 20.f, 1e-4f);
    CHECK_NEAR(v.z, 30.f, 1e-4f);
    CHECK(b == nullptr);  // the pawn has no Base
    CHECK(call(w, ai, "SetFocalPoint", {{arg_vec(Vec3{0.f, 0.f, 0.00001f}), arg_bool(false)}}));
    std::memcpy(&v, ai->props + focal->offset + pos->offset, sizeof v);
    CHECK_EQ(v.z, 0.f);

    uint32_t human = 7;
    put(pawn, "Controller", ai);
    CHECK(call(w, pawn, "IsHumanControlled", {{arg_object(nullptr)}}, reinterpret_cast<uint8_t*>(&human), 4));
    CHECK_EQ(human, 0u);
    CHECK(call(w, pawn, "IsHumanControlled", {{arg_object(pc)}}, reinterpret_cast<uint8_t*>(&human), 4));
    CHECK_EQ(human, 1u);
    put<Object*>(pawn, "Controller", nullptr);

    CHECK(call(w, comp, "SetScale3D", {{arg_vec(Vec3{1.5f, 2.f, 0.5f})}}));
    const Vec3 s = get<Vec3>(comp, "Scale3D");
    CHECK_NEAR(s.x, 1.5f, 1e-6f);
    CHECK_NEAR(s.y, 2.f, 1e-6f);
    CHECK_NEAR(s.z, 0.5f, 1e-6f);
}

TEST(w1_kynapse_service_is_created_again_after_stream_out) {
    auto* f = ready();
    if (!f) return;
    Vm vm(f->lk);
    World world(f->lk, vm);
    Class* type = f->lk.find_class("Kynapse.KynapseWorld");
    CHECK(type != nullptr);
    if (!type) return;
    world.prepare_begin_play();

    Object* first = vm.new_object(type, nullptr, names().make("TestKynapseWorld"));
    CHECK_EQ(world.adopt_streamed_level(nullptr, {first}), size_t(1));
    CHECK(world.sphinx_service() != nullptr);
    world.remove_level({first});
    CHECK(world.sphinx_service() == nullptr);

    Object* second = vm.new_object(type, nullptr, names().make("ReloadedKynapseWorld"));
    CHECK_EQ(world.adopt_streamed_level(nullptr, {second}), size_t(1));
    CHECK(world.sphinx_service() != nullptr);
    world.remove_level({second});
    CHECK(world.sphinx_service() == nullptr);
}

TEST(w1_ability_camera_matches_record_identity_and_signed_id) {
    Fixture* f = ready();
    if (!f) return;
    register_ability_camera_natives(*f->vm);
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "AbilityCameraPawn");
    CHECK(pawn);
    if (!pawn) return;
    Property* first = prop(pawn, "IntNormalCamera");
    Property* second = nullptr;
    if (first) {
        for (Property* p : pawn->cls->all_props) {
            if (p == first || p->pk != PropKind::Struct || p->ref != first->ref) continue;
            second = p;
            break;
        }
    }
    Property* camera_id = member(prop_struct_type(first), "CameraID");
    CHECK(first && second && camera_id);
    if (!first || !second || !camera_id) return;

    auto set_id = [&](Property* record, int32_t id) {
        std::memcpy(pawn->props + record->offset + camera_id->offset, &id, sizeof id);
    };
    auto with_record = [&](const char* name, Property* record) {
        Function* fn = f->vm->find_function(pawn, names().make(name));
        NativeFn native = fn ? f->vm->native_of(fn) : nullptr;
        CHECK(native);
        if (!native) return false;
        const auto& objects = f->lk.objects();
        uint32_t index = 0;
        while (index < objects.size() && f->lk.object(index) != record) ++index;
        CHECK(index < objects.size());
        if (index >= objects.size()) return false;
        uint8_t code[Linker::kScriptPtrSize + 2] = {EX_InstanceVariable};
        code[sizeof code - 1] = EX_EndFunctionParms;
        std::memcpy(code + 1, &index, sizeof index);
        Frame frame;
        frame.node = fn;
        frame.object = pawn;
        frame.code = code;
        frame.code_size = sizeof code;
        uint32_t matched = 0;
        native(*f->vm, frame, pawn, reinterpret_cast<uint8_t*>(&matched));
        return matched != 0;
    };
    set_id(first, -1);
    set_id(second, -1);
    CHECK(!with_record("IsCurAbilityCamera", first));
    with_record("SetCurAbilityCamera", first);
    CHECK(with_record("IsCurAbilityCamera", first));
    CHECK(!with_record("IsCurAbilityCamera", second));
    set_id(first, 3);
    with_record("SetCurAbilityCamera", first);
    set_id(first, 7);
    set_id(second, 7);
    CHECK(with_record("IsCurAbilityCamera", second));
    set_id(second, 8);
    CHECK(!with_record("IsCurAbilityCamera", second));
    CHECK(with_record("IsCurAbilityCamera", first));
    World& world = *f->world;
    with_record("SetCurCameraPreset", first);
    uint32_t status = 0;
    auto read_preset = [&](const char* getter, int32_t expected) {
        std::vector<uint8_t> untouched(size_t(first->size()), 0);
        const int32_t sentinel = 16;
        std::memcpy(untouched.data() + camera_id->offset, &sentinel, sizeof sentinel);
        CHECK(call(world, pawn, getter, {{[&](Property*, uint8_t* at) {
            std::memcpy(at, untouched.data(), untouched.size());
        }}}, reinterpret_cast<uint8_t*>(&status), sizeof status, [&](Function* fn, const uint8_t* parms) {
            const Property* param = fn->own_props.front();
            const auto* expected_record = status ? pawn->props + first->offset : untouched.data();
            CHECK(std::memcmp(parms + param->offset, expected_record, untouched.size()) == 0);
            int32_t id = 0;
            std::memcpy(&id, parms + param->offset + camera_id->offset, sizeof id);
            CHECK_EQ(id, expected);
        }));
    };
    set_id(first, 22);
    read_preset("GetCurCameraPreset", 22);
    CHECK(status);
    Property* active = prop(pawn, "ActiveCameraPresets");
    CHECK(active);
    if (active) {
        auto* list = reinterpret_cast<ScriptArray*>(pawn->props + active->offset);
        array_resize(*list, 1, prop_element_stride(prop_inner(active)));
    }
    CHECK(call(world, pawn, "SetCurCameraPresetNull", {}));
    read_preset("GetCurCameraPreset", 16);
    CHECK_EQ(status, 0u);
    CHECK_EQ(get<ScriptArray>(pawn, "ActiveCameraPresets").max, 0);
    CHECK(with_record("IsCurAbilityCamera", first));
    CHECK(call(world, pawn, "SetCurAbilityCameraNull", {}));
    CHECK(!with_record("IsCurAbilityCamera", first));

    set_id(first, 11);
    with_record("SetCurAbilityCamera", first);
    CHECK(call(world, pawn, "SavePreviousAbilityCamera", {}));
    set_id(first, 12);
    set_id(second, 12);
    CHECK(with_record("IsPreviousAbilityCamera", first));
    CHECK(with_record("IsPreviousAbilityCamera", second));
    read_preset("GetPreviousAbilityCamera", 12);
    CHECK(status);
    set_id(second, 13);
    with_record("SetCurAbilityCamera", second);
    CHECK(call(world, pawn, "RestorePreviousAbilityCamera", {}));
    CHECK(with_record("IsCurAbilityCamera", first));
    read_preset("GetPreviousAbilityCamera", 16);
    CHECK_EQ(status, 0u);

    CHECK(call(world, pawn, "SavePreviousAbilityCamera", {}));
    CHECK(call(world, pawn, "SetCurAbilityCameraNull", {}));
    CHECK(call(world, pawn, "SavePreviousAbilityCamera", {}));
    CHECK(!with_record("IsPreviousAbilityCamera", first));
    read_preset("GetPreviousAbilityCamera", 16);
    CHECK_EQ(status, 0u);
}

namespace {
Object* alice_export(Fixture& fixture, int index) {
    for (const auto& pkg : fixture.lk.packages())
        if (pkg->name() == "AliceGame") return fixture.lk.resolve(pkg.get(), index);
    return nullptr;
}
}

TEST(w1_tv0023_detect_ground_uses_pose_bounds_and_preserves_outs) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* blade_model = alice_export(*f, 44472);
    Object* blade_mesh = get<Object*>(blade_model, "Mesh");
    Object* skeleton = get<Object*>(blade_mesh, "SkeletalMesh");
    Object* mesh = f->make("Engine.SkeletalMeshComponent", nullptr, "GroundProbeMesh");
    Object* asset = f->make("Engine.PhysicsAsset", nullptr, "GroundProbeAsset");
    Object* sentinel = f->make("Engine.PhysicalMaterial", nullptr, "GroundProbeSentinel");
    Object* oil = f->make("Engine.PhysicalMaterial", nullptr, "GroundProbeOil");
    Object* other = f->make("Engine.PhysicalMaterial", nullptr, "GroundProbeOther");
    CHECK(skeleton && mesh && asset && sentinel && oil && other);
    if (!skeleton || !mesh || !asset || !sentinel || !oil || !other) return;
    put(mesh, "SkeletalMesh", skeleton);
    put(mesh, "Scale", 1.f);
    put(mesh, "Scale3D", Vec3{1,1,1});
    const Name root = names().make("Bone_WP1");
    Vec3 pose{};
    Quat orientation{};
    animtree_preload(f->lk);
    const bool posed = animtree_runtime(world, mesh)->bone_transform(root, 1, &pose, &orientation);
    CHECK(posed);
    if (!posed) return;
    const Quat inverse{-orientation.x, -orientation.y, -orientation.z, orientation.w};
    auto place_at = [&](Vec3 world_center) {
        put(mesh, "Translation", Vec3{world_center.x - pose.x, world_center.y - pose.y, world_center.z - pose.z});
    };

    auto make_body = [&](Vec3 half, Vec3 relative, Object* material) -> Object* {
        Object* body = f->make("Engine.RB_BodySetup", asset, "GroundProbeBody");
        const Property* aggregate = prop(body, "AggGeom");
        Struct* type = aggregate ? prop_struct_type(aggregate) : nullptr;
        const Property* boxes = member(type, "BoxElems");
        CHECK(body && boxes);
        if (!body || !boxes) return nullptr;
        put(body, "BoneName", root);
        put(body, "PhysMaterial", material);
        auto* array = reinterpret_cast<ScriptArray*>(body->props + aggregate->offset + boxes->offset);
        const Property* inner = prop_inner(boxes);
        Struct* shape = prop_struct_type(inner);
        array_resize(*array, 1, prop_element_stride(inner));
        auto* bytes = static_cast<uint8_t*>(array->data);
        for (const auto& pair : {std::pair{"X", half.x}, std::pair{"Y", half.y}, std::pair{"Z", half.z}}) {
            const float size = pair.second * 2.f;
            std::memcpy(bytes + member(shape, pair.first)->offset, &size, sizeof size);
        }
        const Property* tm = member(shape, "TM");
        Struct* matrix = prop_struct_type(tm);
        for (const auto& pair : {std::pair{"XPlane", Vec3{1,0,0}}, std::pair{"YPlane", Vec3{0,1,0}},
                                 std::pair{"ZPlane", Vec3{0,0,1}}, std::pair{"WPlane", relative}}) {
            const Property* row = member(matrix, pair.first);
            Struct* type = prop_struct_type(row);
            const Vec3 v = quat_rotate(inverse, pair.second);
            for (const auto& coord : {std::pair{"X", v.x}, std::pair{"Y", v.y}, std::pair{"Z", v.z}})
                std::memcpy(bytes + tm->offset + row->offset + member(type, coord.first)->offset,
                            &coord.second, sizeof coord.second);
        }
        add_object(asset, "BodySetup", body);
        return body;
    };
    auto* indices = reinterpret_cast<ScriptArray*>(asset->props + prop(asset, "BoundsBodies")->offset);
    auto choose = [&](int32_t index) {
        array_resize(*indices, 1, sizeof index);
        std::memcpy(indices->data, &index, sizeof index);
    };
    auto query = [&](Vec3 ground, Vec3 extent, bool expected, Object* material, Vec3 position,
                     Object* first_material) {
        uint32_t result = 0;
        CHECK(call(world, asset, "DetectAABBHitGround",
                   {{arg_object(first_material), arg_vec({-1,-1,-1}), arg_object(mesh),
                     arg_vec(ground), arg_vec(extent), arg_bool(false)}},
                   reinterpret_cast<uint8_t*>(&result), sizeof result,
                   [&](Function* fn, const uint8_t* parms) {
                       Object* out = nullptr;
                       Vec3 loc{};
                       std::memcpy(&out, parms + member(fn, "PhysMat")->offset, sizeof out);
                       std::memcpy(&loc, parms + member(fn, "HitLocation")->offset, sizeof loc);
                       CHECK(out == material);
                       CHECK_NEAR(loc.x, position.x, 1e-4);
                       CHECK_NEAR(loc.y, position.y, 1e-4);
                       CHECK_NEAR(loc.z, position.z, 1e-4);
                   }));
        CHECK_EQ(result != 0, expected);
    };

    Object* first = make_body({4,3,10}, {}, oil);
    CHECK(first);
    if (!first) return;
    choose(0);
    place_at({110,205,15});
    auto bounds = physics_asset_pose_bounds(world, mesh, asset);
    CHECK_NEAR(bounds.min.x, 106.f, 1e-4);
    CHECK_NEAR(bounds.min.y, 202.f, 1e-4);
    CHECK_NEAR(bounds.min.z, 5.f, 1e-4);
    CHECK_NEAR(bounds.max.x, 114.f, 1e-4);
    CHECK_NEAR(bounds.max.y, 208.f, 1e-4);
    CHECK_NEAR(bounds.max.z, 25.f, 1e-4);
    query({100,200,0}, {500,500,5}, true, oil, {110,205,5}, sentinel);
    place_at({110,205,16});
    query({100,200,0}, {500,500,5}, false, sentinel, {-1,-1,-1}, sentinel);

    Object* owner = f->make("Engine.CameraActor", nullptr, "GroundProbeOwner");
    CHECK(owner);
    if (!owner) return;
    put(mesh, "Owner", owner);
    put(owner, "DrawScale", 2.f);
    put(owner, "DrawScale3D", Vec3{1,1,1});
    put(mesh, "Scale", .5f);
    put(mesh, "Translation", Vec3{(110.f-pose.x)*.5f, (205.f-pose.y)*.5f, (15.f-pose.z)*.5f});
    query({100,200,0}, {500,500,5}, true, oil, {110,205,5}, sentinel);
    put<Object*>(mesh, "Owner", nullptr);
    put(mesh, "Scale", 1.f);
    put(mesh, "Scale3D", Vec3{1,2,1});
    put(mesh, "Translation", Vec3{3,2,4});
    query({0,0,0}, {5,5,5}, true, oil, {3,2,5}, sentinel);
    put(mesh, "Scale3D", Vec3{1,1,1});

    auto* bodies = reinterpret_cast<ScriptArray*>(asset->props + prop(asset, "BodySetup")->offset);
    array_resize(*bodies, 0, sizeof(Object*));
    CHECK(make_body({4,2,2}, {}, nullptr));
    place_at({8,1,13});
    query({0,0,10}, {5,5,5}, true, sentinel, {8,1,15}, sentinel);

    array_resize(*bodies, 0, sizeof(Object*));
    CHECK(make_body({1,1,1}, {-4,-2,95}, oil));
    CHECK(make_body({1,1,1}, {}, other));
    choose(1);
    place_at({4,2,5});
    query({0,0,0}, {500,500,5}, true, oil, {4,2,5}, sentinel);
    put_bool(mesh, "bConsiderAllBodiesForBounds", true);
    bounds = physics_asset_pose_bounds(world, mesh, asset);
    CHECK_NEAR(bounds.max.z, 101.f, 1e-4);

    array_resize(*bodies, 0, sizeof(Object*));
    array_resize(*indices, 0, sizeof(int32_t));
    put(mesh, "Translation", Vec3{3,2,4});
    query({0,0,0}, {5,5,5}, true, nullptr, {3,2,5}, nullptr);
}

namespace {
struct GroundCallerCapture {
    Object* ground_actor = nullptr;
    int traces = 0, checks = 0, mask = 0;
    bool trace_actors = false, debug = true;
    Vec3 start{}, end{}, trace_extent{}, ground{}, extent{};
    Object* asset = nullptr;
    Object* mesh = nullptr;
};
GroundCallerCapture* ground_caller = nullptr;

void trace_test_ground(Vm& vm, Frame& frame, Object*, uint8_t* result) {
    auto& capture = *ground_caller;
    ++capture.traces;
    Vec3 scratch{};
    uint8_t info[256]{};
    auto* out = vm.get_ref(frame, reinterpret_cast<uint8_t*>(&scratch));
    vm.get_ref(frame, reinterpret_cast<uint8_t*>(&scratch));
    vm.get_struct(frame, &capture.end, sizeof capture.end);
    vm.get_struct(frame, &capture.start, sizeof capture.start);
    capture.trace_actors = vm.get_bool(frame);
    vm.get_struct(frame, &capture.trace_extent, sizeof capture.trace_extent);
    vm.get_ref(frame, info);
    capture.mask = vm.get_int(frame);
    vm.finish(frame);
    const Vec3 point{3, 7, 0};
    std::memcpy(out, &point, sizeof point);
    if (result) std::memcpy(result, &capture.ground_actor, sizeof capture.ground_actor);
}

void capture_ground_bounds_call(Vm& vm, Frame& frame, Object* asset, uint8_t* result) {
    auto& capture = *ground_caller;
    ++capture.checks;
    Object* material = nullptr;
    Vec3 position{};
    vm.get_ref(frame, reinterpret_cast<uint8_t*>(&material));
    vm.get_ref(frame, reinterpret_cast<uint8_t*>(&position));
    capture.asset = asset;
    capture.mesh = vm.get_object(frame);
    vm.get_struct(frame, &capture.ground, sizeof capture.ground);
    vm.get_struct(frame, &capture.extent, sizeof capture.extent);
    capture.debug = vm.get_bool(frame);
    vm.finish(frame);
    const uint32_t miss = 0;
    if (result) std::memcpy(result, &miss, sizeof miss);
}
} // namespace

TEST(w1_tv0023_ragdoll_caller_traces_before_the_pose_query) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Vm& vm = *f->vm;
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "GroundTracePawn");
    Object* cylinder = f->make("Engine.CylinderComponent", pawn, "GroundTraceCylinder");
    Object* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "GroundTraceMesh");
    Object* skeleton = f->make("Engine.SkeletalMesh", nullptr, "GroundTraceSkeleton");
    Object* asset = f->make("Engine.PhysicsAsset", nullptr, "GroundTraceAsset");
    Object* terrain = f->make("Engine.Terrain", nullptr, "GroundTraceTerrain");
    CHECK(pawn && cylinder && mesh && skeleton && asset && terrain);
    if (!pawn || !cylinder || !mesh || !skeleton || !asset || !terrain) return;
    put(pawn, "Location", Vec3{3,7,60});
    put(pawn, "CollisionComponent", cylinder);
    put(pawn, "CylinderComponent", cylinder);
    put(cylinder, "CollisionHeight", 35.f);

    Struct* slot_type = nullptr;
    auto* slot = link(pawn, "NPCAttachmentComponentsArray", 0, &slot_type);
    const auto* mesh_field = member(slot_type, "CurrentAttachmentMeshComponent");
    const auto* index_field = member(slot_type, "CurrentAttachmentMeshComponentIndex");
    const auto* options_field = member(slot_type, "ComponentSkeletalMeshArray");
    CHECK(slot && mesh_field && index_field && options_field);
    if (!slot || !mesh_field || !index_field || !options_field) return;
    std::memcpy(slot + mesh_field->offset, &mesh, sizeof mesh);
    const int32_t first = 0;
    std::memcpy(slot + index_field->offset, &first, sizeof first);
    auto& options = *reinterpret_cast<ScriptArray*>(slot + options_field->offset);
    const auto* inner = prop_inner(options_field);
    Struct* option = prop_struct_type(inner);
    array_resize(options, 1, prop_element_stride(inner));
    auto* data = static_cast<uint8_t*>(options.data);
    std::memcpy(data + member(option, "ComponentSkeletalMesh")->offset, &skeleton, sizeof skeleton);
    std::memcpy(data + member(option, "RagdollPhysicsAsset")->offset, &asset, sizeof asset);

    const char* trace = "Engine.Actor.Trace";
    const char* overlap = "Engine.PhysicsAsset.DetectAABBHitGround";
    const auto native = [&](const char* path) {
        return vm.native_of(static_cast<Function*>(f->lk.find(path, "Function")));
    };
    const auto old_trace = native(trace);
    const auto old_overlap = native(overlap);
    CHECK(old_trace && old_overlap);
    if (!old_trace || !old_overlap) return;
    GroundCallerCapture capture;
    ground_caller = &capture;
    vm.register_native(trace, trace_test_ground);
    vm.register_native(overlap, capture_ground_bounds_call);
    CHECK(world.event(pawn, "DetectRagDollHitGround"));
    CHECK_EQ(capture.traces, 1);
    CHECK_EQ(capture.checks, 0);
    capture.ground_actor = terrain;
    CHECK(world.event(pawn, "DetectRagDollHitGround"));
    vm.register_native(trace, old_trace);
    vm.register_native(overlap, old_overlap);
    ground_caller = nullptr;
    CHECK_EQ(capture.traces, 2);
    CHECK_EQ(capture.checks, 1);
    CHECK_EQ(capture.mask, 8411);
    CHECK(capture.trace_actors);
    CHECK(!capture.debug);
    const auto matches = [](Vec3 actual, Vec3 expected) {
        return actual.x == expected.x && actual.y == expected.y && actual.z == expected.z;
    };
    CHECK(matches(capture.start, {3,7,60}));
    CHECK(matches(capture.end, {3,7,-25}));
    CHECK(matches(capture.trace_extent, {}));
    CHECK(matches(capture.ground, {3,7,0}));
    CHECK(matches(capture.extent, {500,500,5}));
    CHECK(capture.asset == asset);
    CHECK(capture.mesh == mesh);
}

TEST(w1_spawn_instances_body_components_and_their_animation_nodes) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* component_model = alice_export(*f, 41764);
    Object* model = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "ReviewGruntTemplate");
    CHECK(model && component_model);
    if (!model || !component_model) return;
    Object* body = world.new_subobject(component_model->cls, model, component_model);
    Object* light = f->make("Engine.DynamicLightEnvironmentComponent", model, "GruntLight");
    CHECK(body && light);
    if (!body || !light) return;
    put(model, "Mesh", body);
    put(body, "LightEnvironment", light);
    put_bool(body, "bAttached", true);
    add_object(model, "Components", body);
    add_object(model, "Components", light);

    Object* first = world.spawn(model->cls, nullptr, {}, {}, {}, model, nullptr);
    Object* second = world.spawn(model->cls, nullptr, {}, {}, {}, model, nullptr);
    CHECK(first && second);
    if (!first || !second) return;
    Object* first_body = get<Object*>(first, "Mesh");
    Object* second_body = get<Object*>(second, "Mesh");
    CHECK(first_body && second_body && first_body != second_body && first_body != body && second_body != body);
    if (!first_body || !second_body) return;
    CHECK(first_body->outer == first && second_body->outer == second);
    CHECK(get<ScriptArray>(first, "Components").num > 0);
    const auto first_components = get<ScriptArray>(first, "Components");
    auto** items = static_cast<Object**>(first_components.data);
    CHECK(items && std::find(items, items + first_components.num, first_body) != items + first_components.num);
    Object* first_light = get<Object*>(first_body, "LightEnvironment");
    CHECK(first_light && first_light != light && first_light->outer == first);
    put(first_body, "Scale", 0.375f);
    CHECK(get<float>(second_body, "Scale") != 0.375f);
    CHECK(get<float>(body, "Scale") != 0.375f);

    animtree_preload(f->lk);
    AnimTreeRuntime* first_tree = animtree_runtime(world, first_body);
    AnimTreeRuntime* second_tree = animtree_runtime(world, second_body);
    CHECK(first_tree->valid() && second_tree->valid());
    if (!first_tree->valid() || !second_tree->valid()) return;
    CHECK(get<Object*>(first_body, "Animations") != get<Object*>(second_body, "Animations"));
    CHECK(first_tree->nodes().size() > 1 && second_tree->nodes().size() > 1);
    if (first_tree->nodes().size() > 1 && second_tree->nodes().size() > 1)
        CHECK(first_tree->nodes()[1] != second_tree->nodes()[1]);
    // Each runtime collects only its own instanced nodes, never the cooked
    // template's (through ObjectArchetype) or another spawn's.
    auto owned_by = [](Object* node, Object* component) {
        for (Object* o = node; o; o = o->outer)
            if (o == component) return true;
        return false;
    };
    for (Object* node : first_tree->nodes()) CHECK(owned_by(node, first_body));
    for (Object* node : second_tree->nodes()) CHECK(owned_by(node, second_body));

    CHECK(world.destroy(first));
    CHECK_EQ(get<ScriptArray>(first, "Components").num, 0);
    CHECK(get<Object*>(first_body, "Owner") == nullptr);
    CHECK(!get_bool(first_body, "bAttached"));
    CHECK(get_bool(second_body, "bAttached"));
    CHECK(world.destroy(second));
}

TEST(w1_stream_unload_culls_spawned_pawn_controller_and_owned_meshes) {
    Fixture* f = ready();
    if (!f) return;
    Vm vm(f->lk);
    World world(f->lk, vm);
    Class* pawn_class = f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn");
    Class* controller_class = f->lk.find_class("AliceGame.AliceGameKynapseAIController");
    Class* component_class = f->lk.find_class("Engine.SkeletalMeshComponent");
    CHECK(pawn_class && controller_class && component_class);
    if (!pawn_class || !controller_class || !component_class) return;
    Object* model = vm.new_object(pawn_class, nullptr, {});
    Object* mesh_model = vm.new_object(component_class, model, {});
    put(model, "Mesh", mesh_model);
    add_object(model, "Components", mesh_model);
    Object* pawn = world.spawn(pawn_class, nullptr, {}, {}, {}, model, nullptr);
    Object* controller = world.spawn(controller_class, nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(pawn && controller);
    if (!pawn || !controller) return;
    world.associate_spawned_controller(pawn, controller);
    Object* body = get<Object*>(pawn, "Mesh");
    Object* adornment = world.new_subobject(component_class, pawn, nullptr);
    put(adornment, "ParentAnimComponent", body);
    add_object(pawn, "Components", adornment);
    put_bool(adornment, "bAttached", true);
    const auto removed = world.level_unload_candidates({model, mesh_model});
    CHECK(removed.count(pawn) && removed.count(controller) && removed.count(body) && removed.count(adornment));
    world.remove_level(removed);
    CHECK(!world.is_live(pawn) && !world.is_live(controller));
    CHECK(world.actors().empty());
    CHECK(!get_bool(adornment, "bAttached"));
    CHECK(get<Object*>(adornment, "Owner") == nullptr);
    CHECK(vm.unload_objects(removed).count(adornment));
}

TEST(w1_world_teardown_releases_mesh_runtimes) {
    Fixture* f = ready();
    if (!f) return;
    Object* model = alice_export(*f, 41764);
    CHECK(model);
    if (!model) return;
    Vm vm(f->lk);
    std::optional<World> world(std::in_place, f->lk, vm);
    Object* mesh = world->new_subobject(model->cls, nullptr, model);
    animtree_preload(f->lk);
    auto* runtime = animtree_runtime(*world, mesh);
    CHECK(runtime->valid());
    std::vector<Object*> bound_templates;
    for (Object* node : runtime->nodes())
        if (node->package && get<Object*>(node, "SkelComponent") == mesh)
            bound_templates.push_back(node);
    CHECK(!bound_templates.empty());
    world.reset();
    for (Object* node : bound_templates)
        CHECK(get<Object*>(node, "SkelComponent") == nullptr);
    put<Object*>(mesh, "SkeletalMesh", nullptr);
    world.emplace(f->lk, vm);
    CHECK(!animtree_runtime(*world, mesh)->valid());
}

TEST(w1_second_world_teardown_keeps_live_runtime_assets) {
    Fixture* f = ready();
    if (!f) return;
    Object* model = alice_export(*f, 41764);
    CHECK(model);
    if (!model) return;
    Object* mesh = f->world->new_subobject(model->cls, nullptr, model);
    animtree_preload(f->lk);
    auto* runtime = animtree_runtime(*f->world, mesh);
    CHECK(runtime->valid());
    const SkelMesh* decoded = runtime->mesh();
    CHECK(decoded && !decoded->bones.empty());
    const auto bones = decoded ? decoded->bones.size() : 0;
    {
        Vm vm(f->lk);
        World other(f->lk, vm);
        Object* other_mesh = other.new_subobject(model->cls, nullptr, model);
        CHECK(animtree_runtime(other, other_mesh)->valid());
    }
    // The fixture world still uses the shared decoded mesh and clips.
    CHECK(animtree_runtime(*f->world, mesh) == runtime);
    CHECK(runtime->mesh() == decoded);
    CHECK_EQ(runtime->mesh()->bones.size(), bones);
    runtime->tick(1.0f / 30.0f);
    CHECK(runtime->valid());
    // Unloading the mesh from another world drops its decoded entry, so the
    // fixture world rebuilds instead of keeping a pointer to that entry.
    {
        Vm vm(f->lk);
        World other(f->lk, vm);
        animtree_remove_level(other, {get<Object*>(mesh, "SkeletalMesh")});
    }
    auto* rebuilt = animtree_runtime(*f->world, mesh);
    CHECK(rebuilt->valid());
    CHECK(rebuilt->mesh() && rebuilt->mesh()->bones.size() == bones);
    animtree_reset_component(*f->world, mesh);
}

TEST(w1_other_linker_world_keeps_fixture_animation_cache) {
    Fixture* f = ready();
    if (!f) return;
    Object* model = alice_export(*f, 41764);
    CHECK(model);
    if (!model) return;
    Object* mesh = f->world->new_subobject(model->cls, nullptr, model);
    animtree_preload(f->lk);
    auto* runtime = animtree_runtime(*f->world, mesh);
    CHECK(runtime->valid());
    const SkelMesh* decoded = runtime->mesh();
    {
        // A second linker preloads and dies while the fixture world lives.
        Linker other_lk;
        other_lk.link();
        Vm vm(other_lk);
        World other(other_lk, vm);
        animtree_preload(other_lk);
    }
    CHECK(animtree_runtime(*f->world, mesh) == runtime);
    CHECK(runtime->mesh() == decoded);
    animtree_reset_component(*f->world, mesh);
    auto* rebuilt = animtree_runtime(*f->world, mesh);
    CHECK(rebuilt->valid());
    const size_t bones = decoded ? decoded->bones.size() : 0;
    // A full teardown releases live runtimes instead of leaving them on freed entries.
    animtree_teardown();
    auto* after_teardown = animtree_runtime(*f->world, mesh);
    CHECK(after_teardown->valid());
    CHECK(after_teardown->mesh() && after_teardown->mesh()->bones.size() == bones);
    animtree_preload(f->lk);
    animtree_reset_component(*f->world, mesh);
}

TEST(w1_world_teardown_detaches_cooked_skeletal_attachments) {
    Fixture* f = ready();
    if (!f) return;
    Object* cooked = alice_export(*f, 41764);
    CHECK(cooked && cooked->package && prop(cooked, "AttachedToSkelComponent"));
    if (!cooked || !prop(cooked, "AttachedToSkelComponent")) return;
    const Object* original = get<Object*>(cooked, "AttachedToSkelComponent");
    Vm vm(f->lk);
    Object* spawned_child = nullptr;
    {
        World world(f->lk, vm);
        Object* parent = world.new_subobject(cooked->cls, nullptr, cooked);
        spawned_child = world.new_subobject(cooked->cls, nullptr, cooked);
        world.set_skeletal_attachment(cooked, parent, names().make("WeaponPoint"));
        world.set_skeletal_attachment(spawned_child, parent, names().make("WeaponPoint"));
        CHECK(get<Object*>(cooked, "AttachedToSkelComponent") == parent);
    }
    // The cooked component outlives the world and its spawned parent.
    CHECK(get<Object*>(cooked, "AttachedToSkelComponent") == nullptr);
    CHECK(original == nullptr);
    // A spawned component goes away with its own VM objects.
    CHECK(get<Object*>(spawned_child, "AttachedToSkelComponent") != nullptr);
}

TEST(w1_blade_contact_strips_socket_scale_and_skips_unsupported_victims) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* alice_model = alice_export(*f, 17780);
    Object* blade_model = alice_export(*f, 44472);
    Object* asset = alice_export(*f, 41023);
    CHECK(alice_model && blade_model && asset);
    if (!alice_model || !blade_model || !asset) return;
    const Vec3 origin{40000, 40000, 40000};
    Object* alice = world.spawn(alice_model->cls, nullptr, {}, origin, {}, alice_model, nullptr);
    Object* blade = world.spawn(blade_model->cls, alice, {}, origin, {}, blade_model, nullptr);
    CHECK(alice && blade);
    if (!alice || !blade) return;
    Object* parent = get<Object*>(alice, "Mesh");
    Object* mesh = get<Object*>(blade, "Mesh");
    CHECK(parent && mesh && mesh != get<Object*>(blade_model, "Mesh"));
    if (!parent || !mesh) return;
    animtree_preload(f->lk);
    const Name knife = names().make("knife");
    auto socket = [knife](Property*, uint8_t* at) { std::memcpy(at, &knife, sizeof knife); };
    CHECK(call(world, parent, "AttachComponentToSocket", {{arg_object(mesh), socket}}));
    CHECK(world.skeletal_attachment(mesh).parent == parent);
    CHECK(world.skeletal_attachment(mesh).socket == knife);
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == parent);
    Quat socket_rotation{}, root_rotation{};
    Vec3 socket_location{}, root_location{};
    float socket_scale = 0.f;
    CHECK(animtree_runtime(world, parent)->socket_transform(knife, 0, &socket_location, nullptr,
                                                            &socket_rotation, &socket_scale));
    CHECK_NEAR(socket_scale, 1.25, 1e-5);
    CHECK(animtree_runtime(world, mesh)->bone_transform(names().make("Bone_WP1"), 1,
                                                       &root_location, &root_rotation));
    put(mesh, "Scale", 1.f);
    put(mesh, "Scale3D", Vec3{1.f, 1.f, 1.f});
    put(blade, "DrawScale", 1.f);
    std::vector<MeleeBounds> shapes;
    CHECK(weapon_melee_bounds(world, blade, mesh, asset, shapes, alice));
    CHECK_EQ(shapes.size(), size_t(1));
    if (shapes.size() != 1) return;
    const Quat basis = quat_mul(socket_rotation, root_rotation);
    const Vec3 ux = quat_rotate(basis, {4.442717f, 0, 0});
    const Vec3 uy = quat_rotate(basis, {0, 16.244156f, 0});
    const Vec3 uz = quat_rotate(basis, {0, 0, 30.492199f});
    const auto& box = shapes.front();
    CHECK_NEAR(box.max.x - box.min.x, std::abs(ux.x) + std::abs(uy.x) + std::abs(uz.x), 0.012);
    CHECK_NEAR(box.max.y - box.min.y, std::abs(ux.y) + std::abs(uy.y) + std::abs(uz.y), 0.012);
    CHECK_NEAR(box.max.z - box.min.z, std::abs(ux.z) + std::abs(uy.z) + std::abs(uz.z), 0.012);

    // Both unsupported targets precede a cylinder that overlaps the blade.
    const Vec3 center{(box.min.x + box.max.x) * .5f, (box.min.y + box.max.y) * .5f,
                      (box.min.z + box.max.z) * .5f};
    const Vec3 weapon_offset = get<Vec3>(mesh, "Translation");
    const Vec3 pawn_offset = get<Vec3>(parent, "Translation");
    const Vec3 bone_offset = quat_rotate(socket_rotation,
        {(root_location.x + weapon_offset.x) * socket_scale,
         (root_location.y + weapon_offset.y) * socket_scale,
         (root_location.z + weapon_offset.z) * socket_scale});
    const Vec3 box_offset = quat_rotate(basis, {-0.008269f, -1.900006f, -23.887163f});
    CHECK_NEAR(center.x, socket_location.x + pawn_offset.x + bone_offset.x + box_offset.x, 0.012);
    CHECK_NEAR(center.y, socket_location.y + pawn_offset.y + bone_offset.y + box_offset.y, 0.012);
    CHECK_NEAR(center.z, socket_location.z + pawn_offset.z + bone_offset.z + box_offset.z, 0.012);
    Class* pawn_class = f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn");
    Object* bad_asset = world.spawn(pawn_class, nullptr, {}, center, {}, nullptr, nullptr);
    Object* shapes_only = world.spawn(pawn_class, nullptr, {}, center, {}, nullptr, nullptr);
    Object* valid = world.spawn(pawn_class, nullptr, {}, center, {}, nullptr, nullptr);
    CHECK(bad_asset && shapes_only && valid);
    if (!bad_asset || !shapes_only || !valid) return;
    for (Object* target : {bad_asset, shapes_only, valid}) {
        put_bool(target, "bHidden", false);
        put(target, "Health", int32_t(25));
    }
    put(bad_asset, "PawnDamageCollisionModeFilter", uint8_t(1));
    put(shapes_only, "PawnDamageCollisionModeFilter", uint8_t(2));
    put(valid, "PawnDamageCollisionModeFilter", uint8_t(0));
    put(valid, "AbsKnockBackScale", -1.f);
    put(valid, "AbsKnockBackTotalTime", -1.f);
    Struct* reaction_type = nullptr;
    uint8_t* reaction = link(valid, "TakeDamageAnimArray", 2, &reaction_type);
    CHECK(reaction && reaction_type);
    if (reaction && reaction_type) {
        Property* knockback = member(reaction_type, "bKnockBack");
        bool_set(knockback, reaction + knockback->offset, true);
    }
    put(bad_asset, "CurrentCollisionPhysicsAssetID", int32_t(24));
    Object* bad_mesh = get<Object*>(bad_asset, "Mesh");
    put(bad_mesh, "PhysicsAsset", asset);
    put<Object*>(bad_mesh, "SkeletalMesh", nullptr);
    Object* cylinder = get<Object*>(valid, "CylinderComponent");
    put(cylinder, "CollisionRadius", 20.f);
    put(cylinder, "CollisionHeight", 20.f);
    Object* controller = f->make("Engine.PlayerController", nullptr, "ReviewMeleeInstigator");
    Object* game = f->make("AliceGame.AliceGameInfo", nullptr, "ReviewMeleeGame");
    Object* original_game = world.get_object(world.world_info(), "Game");
    world.set_object(world.world_info(), "Game", game);
    put(alice, "Controller", controller);
    put(blade, "AttackCollisionMode", uint8_t(2));
    put(blade, "SelfCollisionMode", uint8_t(1));
    put(blade, "CurrentDamageStrength", uint8_t(2));
    put(blade, "CurrentKnockBackParamID", int32_t(4));
    static const ConfigDb config{{ConfigFile{"", "AliceWeapon.ini", "AliceWeapon", {
        ConfigSection{"AliceGame.VorpalBlade", {{"KnockBackParameter[4]", "(KnockBackScale=-75,KnockBackTotalTime=0.25)"}}}
    }}}};
    world.set_game_config(config);
    Object* valid_mesh = get<Object*>(valid, "Mesh");
    CHECK(valid_mesh);
    put(blade, "WeaponMeleeRange", 300.f);
    put_bool(blade, "bMeleeWeaponAbility", true);
    put_bool(blade, "bMeleeAttackCollisionTestActive", true);
    // TV-0027 body-contact-prehit: PreAttackHit(victim, 1, false, -1) comes
    // before the contact is registered and before the damage.
    struct PreHit { Object* pawn; int32_t count; bool shield; int32_t index; int32_t rows; int32_t health; };
    std::vector<PreHit> prehits;
    set_pre_attack_hit_observer([&](Object* weapon, Object* pawn, int32_t count, bool shield, int32_t index) {
        if (weapon != blade) return;
        Object* tracker = get<Object*>(blade, "MeleeAttackActorList");
        const int32_t rows = tracker ? get<ScriptArray>(tracker, "AttackPawnList").num : 0;
        prehits.push_back({pawn, count, shield, index, rows, get<int32_t>(pawn, "Health")});
    });
    weapon_melee_tick(world, blade);
    world.set_object(world.world_info(), "Game", original_game);
    CHECK_EQ(prehits.size(), size_t(1));
    if (!prehits.empty()) {
        CHECK(prehits[0].pawn == valid);
        CHECK_EQ(prehits[0].count, 1);
        CHECK(!prehits[0].shield);
        CHECK_EQ(prehits[0].index, -1);
        CHECK_EQ(prehits[0].rows, 0);
        CHECK_EQ(prehits[0].health, 25);
    }
    CHECK(world.notes().count("MeleeAttackPawnCollisionCheck: selected victim asset has no supported live bone bounds"));
    CHECK(world.notes().count("MeleeAttackPawnCollisionCheck: per-bone shapes are not implemented"));
    const auto hits = get<ScriptArray>(get<Object*>(blade, "MeleeAttackActorList"), "AttackPawnList");
    CHECK_EQ(hits.num, 1);
    CHECK_NEAR(get<float>(valid_mesh, "FakeRootMotionScale"), -75.f, 1e-5);
    CHECK_NEAR(get<float>(valid_mesh, "FakeRootMotionTotalTime"), .25f, 1e-5);
    CHECK_EQ(get<uint8_t>(valid_mesh, "FakeRootMotionMode"), 3);
    // TV-0027 rejected-candidate-no-prehit: the repeat gate rejects the same
    // victim before either lane, so there is no PreAttackHit.
    world.set_object(world.world_info(), "Game", game);
    weapon_melee_tick(world, blade);
    world.set_object(world.world_info(), "Game", original_game);
    CHECK_EQ(prehits.size(), size_t(1));
    CHECK_EQ(get<ScriptArray>(get<Object*>(blade, "MeleeAttackActorList"), "AttackPawnList").num, 1);
    set_pre_attack_hit_observer({});
    if (hits.num == 1) {
        put(valid, "AbsKnockBackScale", 14.f);
        put(valid, "AbsKnockBackTotalTime", .75f);
        put_bool(blade, "bNeedMeleeAttackCollisionCheckThisFrame", false);
        auto* tracker = get<Object*>(blade, "MeleeAttackActorList");
        auto* rows = reinterpret_cast<ScriptArray*>(tracker->props + prop(tracker, "AttackPawnList")->offset);
        rows->num = 0;
        world.set_object(world.world_info(), "Game", game);
        weapon_melee_tick(world, blade);
        world.set_object(world.world_info(), "Game", original_game);
        CHECK_NEAR(get<float>(valid_mesh, "FakeRootMotionScale"), 14.f, 1e-5);
        CHECK_NEAR(get<float>(valid_mesh, "FakeRootMotionTotalTime"), .75f, 1e-5);
    }
    CHECK(call(world, parent, "DetachComponent", {{arg_object(mesh)}}));
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == nullptr);
    CHECK(world.skeletal_attachment(mesh).socket.none());
    CHECK(call(world, parent, "AttachComponentToSocket", {{arg_object(mesh), socket}}));
    put(mesh, "Owner", alice);
    put_bool(mesh, "bAttached", true);
    add_object(alice, "Components", mesh);
    CHECK(call(world, alice, "DetachComponent", {{arg_object(mesh)}}));
    CHECK(get<Object*>(mesh, "Owner") == nullptr);
    // AActor::DetachComponent leaves the skeletal attachment (UE3
    // UnScript.cpp:4264); only the mesh's own DetachComponent clears it.
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == parent);
    CHECK(world.skeletal_attachment(mesh).socket == knife);
    CHECK(call(world, parent, "DetachComponent", {{arg_object(mesh)}}));
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == nullptr);
    CHECK(world.skeletal_attachment(mesh).socket.none());
    CHECK(call(world, parent, "AttachComponentToSocket", {{arg_object(mesh), socket}}));
    put(mesh, "Owner", alice);
    add_object(alice, "Components", mesh);
    CHECK(call(world, mesh, "DetachFromAny", {}));
    CHECK(world.skeletal_attachment(mesh).socket.none());
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == nullptr);
    for (Object* actor : {valid, shapes_only, bad_asset, blade, alice}) CHECK(world.destroy(actor));
}

// One code path on host and Vita: the World keeps the skeletal attachment
// record on both builds. Actor.DetachComponent leaves AttachedToSkelComponent,
// so a later DetachFromAny takes the mesh branch and clears the attachment,
// the mesh's Attachments entry and the owner's AllComponents row.
TEST(w1_actor_detach_keeps_skeletal_attachment_for_detach_from_any) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* alice_model = alice_export(*f, 17780);
    Object* blade_model = alice_export(*f, 44472);
    CHECK(alice_model && blade_model);
    if (!alice_model || !blade_model) return;
    const Vec3 origin{42000, 40000, 40000};
    Object* alice = world.spawn(alice_model->cls, nullptr, {}, origin, {}, alice_model, nullptr);
    Object* blade = world.spawn(blade_model->cls, alice, {}, origin, {}, blade_model, nullptr);
    CHECK(alice && blade);
    if (!alice || !blade) return;
    Object* parent = get<Object*>(alice, "Mesh");
    Object* mesh = get<Object*>(blade, "Mesh");
    CHECK(parent && mesh);
    if (!parent || !mesh) return;
    const Name knife = names().make("knife");
    auto socket = [knife](Property*, uint8_t* at) { std::memcpy(at, &knife, sizeof knife); };
    auto listed = [&] {
        const auto attachments = get<ScriptArray>(parent, "Attachments");
        Property* p = prop(parent, "Attachments");
        Struct* entry = static_cast<Struct*>(prop_inner(p)->ref);
        Property* component = entry->find_prop(names().make("Component"));
        const int32_t stride = prop_inner(p)->elem_size;
        int count = 0;
        for (int32_t i = 0; i < attachments.num; ++i) {
            Object* child = nullptr;
            std::memcpy(&child, static_cast<uint8_t*>(attachments.data) + size_t(i) * size_t(stride) +
                                    component->offset, sizeof child);
            count += child == mesh;
        }
        return count;
    };
    CHECK(call(world, parent, "AttachComponentToSocket", {{arg_object(mesh), socket}}));
    put(mesh, "Owner", alice);
    put_bool(mesh, "bAttached", true);
    add_object(alice, "Components", mesh);
    add_object(alice, "AllComponents", mesh);
    CHECK_EQ(listed(), 1);

    CHECK(call(world, alice, "DetachComponent", {{arg_object(mesh)}}));
    CHECK(get<Object*>(mesh, "Owner") == nullptr);
    CHECK(!get_bool(mesh, "bAttached"));
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == parent);
    CHECK(world.skeletal_attachment(mesh).parent == parent);
    CHECK(world.skeletal_attachment(mesh).socket == knife);
    CHECK_EQ(listed(), 1);

    put(mesh, "Owner", alice);
    put_bool(mesh, "bAttached", true);
    CHECK(call(world, mesh, "DetachFromAny", {}));
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == nullptr);
    CHECK(world.skeletal_attachment(mesh).parent == nullptr);
    CHECK_EQ(listed(), 0);
    CHECK(get<Object*>(mesh, "Owner") == nullptr);
    CHECK(!get_bool(mesh, "bAttached"));
    for (Object* actor : {blade, alice}) CHECK(world.destroy(actor));
}

TEST(w1_damage_uses_weapon_config_live_multiplier_and_npc_activation_overrides) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* blade = f->make("AliceGame.VorpalBlade", nullptr, "ReviewDamageBlade");
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "ReviewDamageOwner");
    Object* npc = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "ReviewDamageNpc");
    Object* weapon = f->make("AliceGame.NPCWeapon_General_Melee_Blunt1", nullptr, "ReviewDamageNpcWeapon");
    Object* game = f->make("AliceGame.AliceGameInfo", nullptr, "ReviewDamageInfo");
    CHECK(blade && pawn && npc && weapon && game);
    if (!blade || !pawn || !npc || !weapon || !game) return;
    static const ConfigDb config{{ConfigFile{"", "AliceWeapon.ini", "AliceWeapon", {
        ConfigSection{"AliceGame.VorpalBlade", {{"MeleeDamage[0]", "(DamageVelue[0]=5,DamageVelue[1]=7)"},
                                                {"MeleeDamage[1]", "(DamageVelue[0]=11,DamageVelue[1]=13)"}}}
    }}}};
    world.set_game_config(config);
    Object* original_game = world.get_object(world.world_info(), "Game");
    world.set_object(world.world_info(), "Game", game);
    put(game, "GameDifficulty", 2.f);
    put(game, "AliceWeaponDamageMultiplier", std::array<float, 4>{1.f, 1.f, 1.5f, 1.f});
    put(pawn, "IncraseDamagePercent", 250.f);
    put(blade, "WeaponLevel", int32_t(2));
    put(blade, "ComboMaxIndex", int32_t(2));
    int32_t damage = -1;
    for (const auto& sample : {std::pair{uint8_t(0), 16}, std::pair{uint8_t(2), 19},
                               std::pair{uint8_t(3), 16}}) {
        put(blade, "CurrentComboState", sample.first);
        CHECK(weapon_melee_damage(world, blade, pawn, npc, false, &damage));
        CHECK_EQ(damage, sample.second);
    }
    put(blade, "WeaponLevel", int32_t(3));
    put(blade, "MeleeDamage", std::array<int32_t, 6>{6, 8, 1, 1, 1, 1});
    CHECK(weapon_melee_damage(world, blade, pawn, npc, false, &damage));
    CHECK_EQ(damage, 9);
    world.set_melee_activation(blade, {9.f, false, -1});
    CHECK(weapon_melee_damage(world, blade, pawn, npc, false, &damage));
    CHECK_EQ(damage, 13);
    CHECK(call(world, weapon, "SendActiveMeleeAttackMessage", {{[](Property* p, uint8_t* record) {
        Struct* type = prop_struct_type(p);
        const float amount = 8.75f;
        const int32_t override = 3;
        Property* active = member(type, "bNPCWeaponCanAttackOtherNPC");
        bool_set(active, record + active->offset, true);
        std::memcpy(record + member(type, "AttackDamage")->offset, &amount, sizeof amount);
        std::memcpy(record + member(type, "DamageForNPCs")->offset, &override, sizeof override);
    }}}));
    weapon_melee_tick(world, weapon);
    CHECK(weapon_melee_damage(world, weapon, npc, pawn, true, &damage));
    CHECK_EQ(damage, 8);
    CHECK(weapon_melee_damage(world, weapon, npc, npc, true, &damage));
    CHECK_EQ(damage, 3);
    world.set_melee_activation(weapon, {});
    CHECK(!weapon_melee_damage(world, weapon, npc, npc, true, &damage));
    world.set_object(world.world_info(), "Game", original_game);
}

TEST(w1_alice_pawn_state_natives_use_live_bits_and_repeat_air_control_saves) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "CombatStatePawn");
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "CombatStateController");
    CHECK(pawn && pc);
    if (!pawn || !pc) return;
    uint32_t result = 0;
    auto predicate = [&](Object* object, const char* name) {
        CHECK(call(world, object, name, {}, reinterpret_cast<uint8_t*>(&result), sizeof result));
        return result != 0;
    };
    world.set_bool(pawn, "bEndingSpecialMove", true);
    for (uint8_t move : {19, 20, 28, 29}) {
        world.set_byte(pawn, "SpecialMove", move);
        CHECK_EQ(predicate(pawn, "IsDoingRangeBlendSpecialMove"), move >= 20 && move <= 28);
    }
    CHECK(call(world, pawn, "ActivateShieldBlocking", {{arg_bool(true)}}));
    CHECK(predicate(pawn, "IsShieldBlocking"));
    CHECK(call(world, pawn, "ActivateShieldBlocking", {{arg_bool(false)}}));
    CHECK(!predicate(pawn, "IsShieldBlocking"));
    CHECK(call(world, pawn, "EnableTranslateIK", {{arg_bool(true)}}));
    CHECK(world.get_bool(pawn, "bUseTranslateIK"));
    CHECK(call(world, pawn, "EnableTranslateIK", {{arg_bool(false)}}));
    CHECK(!world.get_bool(pawn, "bUseTranslateIK"));
    // TV-0021 air-control-repeated-disable-overwrites-backup.
    world.set_float(pawn, "AirControl", .5f);
    world.set_float(pawn, "OldAirControl", .25f);
    for (const auto& [enable, backup] : {std::pair{false, .5f}, std::pair{false, 0.f}, std::pair{true, 0.f}}) {
        CHECK(call(world, pawn, "EnableAirControl", {{arg_bool(enable)}}));
        CHECK_EQ(world.get_float(pawn, "AirControl"), 0.f);
        CHECK_EQ(world.get_float(pawn, "OldAirControl"), backup);
    }
    world.set_float(pawn, "OldAirControl", .5f);
    CHECK(call(world, pawn, "EnableAirControl", {{arg_bool(true)}}));
    CHECK_EQ(world.get_float(pawn, "AirControl"), .5f);
    CHECK_EQ(world.get_float(pawn, "OldAirControl"), .5f);

    // TV-0021 enable-collision-controller-suppresses-blocking.
    Object* cylinder = f->make("Engine.CylinderComponent", pawn, "CombatStateCylinder");
    CHECK(cylinder);
    if (!cylinder) return;
    put(pawn, "CollisionComponent", cylinder);
    world.set_object(pawn, "Controller", pc);
    world.set_bool(pc, "bCinematicMode", true);
    CHECK(call(world, pawn, "EnableCollision", {{arg_bool(true)}}));
    CHECK_EQ(world.get_byte(pawn, "CollisionType"), 2);
    CHECK_EQ(world.get_byte(pawn, "ReplicatedCollisionType"), 2);
    CHECK(world.get_bool(pawn, "bCollideWorld"));
    CHECK(world.get_bool(cylinder, "BlockActors"));
    CHECK(world.get_bool(cylinder, "BlockRigidBody"));
    world.set_bool(pc, "bCheatFlying", true);
    CHECK(call(world, pawn, "EnableCollision", {{arg_bool(true)}}));
    CHECK_EQ(world.get_byte(pawn, "CollisionType"), 4);
    CHECK(!world.get_bool(pawn, "bCollideWorld"));
    CHECK(world.get_bool(pawn, "bCollideActors"));
    CHECK(world.get_bool(cylinder, "CollideActors"));
    CHECK(!world.get_bool(cylinder, "BlockActors"));
    CHECK(!world.get_bool(cylinder, "BlockRigidBody"));
    put<Object*>(pawn, "CylinderComponent", nullptr);
    CHECK(predicate(pawn, "CanUnShrinking"));
}

TEST(w1_unshrink_uses_live_play_fallback_and_base_floor_threshold) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "UnshrinkPawn");
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "UnshrinkController");
    Object* cheat = f->make("AliceGame.AliceCheatManager", pc, "UnshrinkOffsets");
    Object* cylinder = f->make("Engine.CylinderComponent", pawn, "UnshrinkCylinder");
    Object* base = world.spawn(f->lk.find_class("Engine.Trigger"), nullptr, {}, {900000,0,20}, {}, nullptr, nullptr);
    Object* base_cylinder = f->make("Engine.CylinderComponent", base, "UnshrinkBaseCylinder");
    CHECK(pawn && pc && cheat && cylinder && base && base_cylinder);
    if (!pawn || !pc || !cheat || !cylinder || !base || !base_cylinder) return;

    put(pawn, "CylinderComponent", cylinder);
    world.set_object(pawn, "Controller", pc);
    world.set_object(pawn, "Base", base);
    world.set_object(pc, "CheatManager", cheat);
    world.set_float(cheat, "fUnshrinkBaseOffsetZ", 3.f);
    world.set_vec(pawn, "Location", {900000,0,12});
    world.set_float(pawn, "UnshrinkRadius", 8.f);
    world.set_float(pawn, "UnshrinkHeight", 10.f);
    world.set_float(cylinder, "CollisionHeight", 5.f);
    put(base, "CollisionComponent", base_cylinder);
    world.set_float(base_cylinder, "CollisionHeight", 2.f);
    world.set_float(base_cylinder, "CollisionRadius", 2.f);
    world.set_bool(base, "bCollideActors", true);
    world.set_byte(base, "CollisionType", 2);
    pawn->archetype = base;

    auto verify = [&](bool allowed, float stored_z) {
        uint32_t result = 0;
        CHECK(call(world, pawn, "CanUnShrinking", {}, reinterpret_cast<uint8_t*>(&result), sizeof result));
        CHECK_EQ(result != 0, allowed);
        CHECK_EQ(world.get_vec(pawn, "LastSafeVerifyUnShrinkPoint").z, stored_z);
        CHECK_EQ(world.get_vec(pawn, "Location").z, 12.f);
        CHECK_EQ(world.get_float(cylinder, "CollisionHeight"), 5.f);
    };
    Object* info = world.world_info();
    const bool saved_play = world.get_bool(info, "bBegunPlay");
    Object* cdo = pawn->cls->cdo;
    Object* original_cylinder = get<Object*>(cdo, "CylinderComponent");
    put<Object*>(cdo, "CylinderComponent", nullptr);
    world.set_bool(info, "bBegunPlay", true);
    world.set_vec(pawn, "LastSafeVerifyUnShrinkPoint", {1,2,3});
    verify(true, 3.f);
    put(cdo, "CylinderComponent", original_cylinder);

    world.set_bool(info, "bBegunPlay", false);
    world.set_vec(pawn, "Floor", {0,0,.79f});
    verify(false, 0.f);
    world.set_byte(pawn, "Physics", 15);
    verify(true, 0.f);
    world.set_vec(pawn, "Floor", {0,0,.8f});
    verify(true, 20.f);
    world.set_bool(info, "bBegunPlay", saved_play);
    world.remove_level({base, base_cylinder});
    CHECK(std::find(world.actors().begin(), world.actors().end(), base) == world.actors().end());
}

TEST(w1_attack_target_uses_the_selected_lane_and_compatible_primary) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "LanePawn");
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "LaneController");
    Object* grunt = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "LaneGrunt");
    Object* alternate = f->make("Engine.Actor", nullptr, "LaneAlternate");
    Object* other = f->make("Engine.Actor", nullptr, "LaneOther");
    CHECK(pawn && pc && grunt && alternate && other);
    if (!pawn || !pc || !grunt || !alternate || !other) return;
    auto target = [&] {
        Object* result = nullptr;
        CHECK(call(world, pawn, "GetCurrentAttackTargetActor", {}, reinterpret_cast<uint8_t*>(&result), sizeof result));
        return result;
    };
    CHECK(target() == nullptr);
    world.set_object(pawn, "Controller", pc);
    world.set_object(pc, "TargetingActor", grunt);
    world.set_object(pc, "PreTargetingActor", other);
    auto store_lane = [&](const char* name, Object* value) {
        const Property* record = prop(pc, name);
        Property* field = member(record ? prop_struct_type(record) : nullptr, "Pawn");
        CHECK(record && field);
        if (field) std::memcpy(pc->props + record->offset + field->offset, &value, sizeof value);
    };
    store_lane("TargetNPCSocket", alternate);
    store_lane("PreTargetNPCSocket", grunt);
    world.set_bool(pc, "bTargetingModeActive", false);
    CHECK(target() == other);
    world.set_bool(pc, "bTargetingModeActive", true);
    CHECK(target() == alternate);
    store_lane("TargetNPCSocket", nullptr);
    CHECK(target() == grunt);
    world.set_object(pc, "TargetingActor", nullptr);
    CHECK(target() == nullptr);
    world.set_object(pc, "PreTargetingActor", grunt);
    store_lane("PreTargetNPCSocket", alternate);
    world.set_bool(pc, "bTargetingModeActive", false);
    CHECK(target() == alternate);
    world.set_object(pawn, "Controller", f->make("Engine.PlayerController", nullptr, "NonAliceController"));
    CHECK(target() == nullptr);
}

TEST(w1_player_camera_native_math_and_track_keep_script_visible_outputs) {
    Fixture* f = ready();
    if (!f) return;
    register_ability_camera_natives(*f->vm);
    World& world = *f->world;
    Object* camera = f->make("AliceGame.AlicePlayerCamera", nullptr, "CombatTestCamera");
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "CameraTestController");
    CHECK(camera && pc);
    if (!camera || !pc) return;
    auto bytes = [](const auto& value) {
        return [value](Property*, uint8_t* at) { std::memcpy(at, &value, sizeof value); };
    };
    using Matrix = std::array<float, 16>;
    Matrix view{};
    CHECK(call(world, camera, "CalcViewMatrix", {{bytes(Rot3{}), arg_vec({10,20,30})}},
               reinterpret_cast<uint8_t*>(view.data()), sizeof view));
    CHECK((view == Matrix{0,0,1,0, 1,0,0,0, 0,1,0,0, -20,-30,-10,1}));
    CHECK(call(world, camera, "CalcViewMatrix", {{bytes(Rot3{0,16384,16384}), arg_vec({10,20,30})}},
               reinterpret_cast<uint8_t*>(view.data()), sizeof view));
    const Matrix inverse{0,-1,0,0, 0,0,1,0, -1,0,0,0, 30,10,-20,1};
    for (size_t i = 0; i < view.size(); ++i) CHECK_NEAR(view[i], inverse[i], 1e-4);
    Matrix wrapped{};
    CHECK(call(world, camera, "CalcViewMatrix", {{bytes(Rot3{0,INT32_MAX,16387}), arg_vec({10,20,30})}},
               reinterpret_cast<uint8_t*>(view.data()), sizeof view));
    CHECK(call(world, camera, "CalcViewMatrix", {{bytes(Rot3{0,65532,16384}), arg_vec({10,20,30})}},
               reinterpret_cast<uint8_t*>(wrapped.data()), sizeof wrapped));
    CHECK(view == wrapped);
    const Matrix perspective{1,0,0,0, 0,1,0,0, 0,0,1,1, 0,0,0,0};
    put(camera, "PerspectiveMatrix", perspective);
    Matrix cached{};
    CHECK(call(world, camera, "GetPerspectiveMatrix", {}, reinterpret_cast<uint8_t*>(cached.data()), sizeof cached));
    CHECK(cached == perspective);
    world.set_float(camera, "ClipX", 120.f);
    world.set_float(camera, "ClipY", 80.f);
    std::array<float, 4> plane{};
    CHECK(call(world, camera, "ProjectWithMatrix", {{bytes(perspective), arg_vec({2,-3,-2})}},
               reinterpret_cast<uint8_t*>(plane.data()), sizeof plane));
    CHECK((plane == std::array<float,4>{-60,60,1,-2}));
    const Matrix negative_w{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,-2};
    world.set_float(camera, "ClipX", 640.f);
    world.set_float(camera, "ClipY", 480.f);
    CHECK(call(world, camera, "ProjectWithMatrix", {{bytes(negative_w), arg_vec({2,4,8})}},
               reinterpret_cast<uint8_t*>(plane.data()), sizeof plane));
    CHECK((plane == std::array<float,4>{-320,-480,-4,-2}));
    CHECK(call(world, camera, "ProjectWithMatrix", {{bytes(perspective), arg_vec({2,-3,0})}},
               reinterpret_cast<uint8_t*>(plane.data()), sizeof plane));
    CHECK(std::isinf(plane[0]) && plane[0] > 0);
    CHECK(std::isinf(plane[1]) && plane[1] < 0);
    CHECK(std::isnan(plane[2]));
    CHECK_EQ(plane[3], 0.f);

    const Property* track = prop(camera, "CameraTrackInst");
    Struct* track_type = track ? prop_struct_type(track) : nullptr;
    Property* keys = member(track_type, "KeyArray");
    CHECK(keys);
    if (!keys) return;
    auto* array = reinterpret_cast<ScriptArray*>(camera->props + track->offset + keys->offset);
    Property* inner = prop_inner(keys);
    Struct* row = prop_struct_type(inner);
    auto sample = [&](float time, bool want, Vec3 point, Rot3 rotation) {
        uint32_t got = 0;
        CHECK(call(world, camera, "GetPositionOnCameraTrack", {{arg_float(time), arg_vec({9,9,9}), bytes(Rot3{9,9,9})}},
            reinterpret_cast<uint8_t*>(&got), sizeof got, [&](Function* fn, const uint8_t* parms) {
                Vec3 pos{}; Rot3 rot{};
                std::memcpy(&pos, parms + member(fn, "OutPosition")->offset, sizeof pos);
                std::memcpy(&rot, parms + member(fn, "OutRotation")->offset, sizeof rot);
                CHECK_EQ(pos.x, point.x); CHECK_EQ(pos.y, point.y); CHECK_EQ(pos.z, point.z);
                CHECK_EQ(rot.pitch, rotation.pitch); CHECK_EQ(rot.yaw, rotation.yaw); CHECK_EQ(rot.roll, rotation.roll);
            }));
        CHECK_EQ(got != 0, want);
    };
    sample(0.f, false, {9,9,9}, {9,9,9});
    array_resize(*array, 2, prop_element_stride(inner));
    for (int i = 0; i < 2; ++i) {
        auto* entry = static_cast<uint8_t*>(array->data) + i * prop_element_stride(inner);
        auto write = [&](const char* field, auto value) {
            if (Property* p = member(row, field)) std::memcpy(entry + p->offset, &value, sizeof value);
        };
        write("ElapsedTime", 4.f);
        write("KeyTime", 2.f);
        write("PrevPos", i == 0 ? Vec3{1,1,1} : Vec3{});
        write("CurrentPos", i == 0 ? Vec3{1,1,1} : Vec3{10,20,30});
        write("PrevRot", i == 0 ? Rot3{} : Rot3{65530,10,0});
        write("CurrentRot", i == 0 ? Rot3{} : Rot3{6,65526,0});
    }
    sample(1.f, true, {1,1,1}, {});
    sample(5.f, true, {5,10,15}, {65536,0,0});
    const float zero = 0.f;
    auto* last = static_cast<uint8_t*>(array->data) + prop_element_stride(inner);
    std::memcpy(last + member(row, "KeyTime")->offset, &zero, sizeof zero);
    sample(4.f, true, {10,20,30}, {65542,-10,0});
    float elapsed = 0.f;
    CHECK(call(world, camera, "GetCameraTrackElapsedTime", {{arg_float(2.f)}},
               reinterpret_cast<uint8_t*>(&elapsed), sizeof elapsed));
    CHECK_EQ(elapsed, 2.f);
    CHECK(call(world, camera, "GetCameraTrackElapsedTime", {{arg_float(-.5f)}},
               reinterpret_cast<uint8_t*>(&elapsed), sizeof elapsed));
    CHECK_EQ(elapsed, 1.5f);
    CHECK(call(world, pc, "DoCrossHairLineCheck", {{arg_vec({999999,0,0}), arg_vec({999999,1,0})}}));
    CHECK(world.get_object(pc, "AimingReticuleTarget") == nullptr);
    CHECK_EQ(world.get_vec(pc, "CrossHairLocation").y, 1.f);
}

TEST(w1_crosshair_orders_baked_and_live_hits_after_input_pawn_projection) {
    Fixture* f = ready();
    if (!f) return;
    register_ability_camera_natives(*f->vm);
    World& world = *f->world;
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "TraceController");
    Object* input_pawn = f->make("AliceGame.AlicePawn", nullptr, "TraceInputPawn");
    Object* base_pawn = f->make("Engine.Pawn", nullptr, "TraceControllerPawn");
    Object* baked_target = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TraceBakedTarget");
    Object* unrelated = f->make("Engine.Actor", nullptr, "TraceUnrelated");
    Object* obstruction = f->make("Engine.InterpActor", nullptr, "TraceObstruction");
    Object* live_target = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"),
                                      nullptr, {}, {8,0,0}, {}, nullptr, nullptr);
    CHECK(pc && input_pawn && base_pawn && baked_target && unrelated && obstruction && live_target);
    if (!pc || !input_pawn || !base_pawn || !baked_target || !unrelated || !obstruction || !live_target) return;
    Object* cylinder = f->make("Engine.CylinderComponent", live_target, "TraceCylinder");
    CHECK(cylinder);
    if (!cylinder) return;
    world.set_float(cylinder, "CollisionRadius", 1.f);
    world.set_float(cylinder, "CollisionHeight", 2.f);
    put(live_target, "CollisionComponent", cylinder);
    for (auto* object : {baked_target, unrelated, obstruction, live_target})
        world.set_bool(object, "bCollideActors", true);
    world.set_vec(input_pawn, "Location", {4,3,0});
    world.set_vec(base_pawn, "Location", {8,0,0});
    world.set_object(pc, "MyAlicePawn", input_pawn);
    world.set_object(pc, "Pawn", base_pawn);
    world.set_object(pc, "TargetingActor", live_target);

    GeometryCollisionWorld collision;
    collision.geometry.add_box({3,0,0}, {.25f,1,1}, baked_target);
    collision.geometry.add_box({5,0,0}, {.25f,1,1}, unrelated);
    collision.geometry.add_box({6,0,0}, {.25f,1,1}, obstruction);
    collision.geometry.finalize();
    auto* previous = collision_world();
    set_collision_world(&collision);
    auto check = [&](Object* want, float x) {
        CHECK(call(world, pc, "DoCrossHairLineCheck", {{arg_vec({0,0,0}), arg_vec({10,0,0})}}));
        CHECK(world.get_object(pc, "AimingReticuleTarget") == want);
        CHECK_NEAR(world.get_vec(pc, "AimingReticuleLocation").x, x, 1e-5);
        CHECK_EQ(world.get_vec(pc, "CrossHairLocation").x, 10.f);
        CHECK(world.get_object(pc, "TargetingActor") == live_target);
    };
    check(nullptr, 0.f);
    world.set_bool(obstruction, "bCollideActors", false);
    check(live_target, 7.f);
    world.set_object(pc, "MyAlicePawn", nullptr);
    check(baked_target, 2.75f);
    set_collision_world(previous);
    CHECK(world.destroy(live_target));
}

TEST(w1_alice_key_natives_read_full_names_and_keep_signed_index_rules) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* engine = f->make("AliceGame.AliceGameEngine", nullptr, "KeyNativeFixture");
    CHECK(engine);
    if (!engine) return;
    Property* table = prop(engine, "AliceKeys");
    CHECK(table && table->array_dim == 66);
    if (!table || table->array_dim != 66) return;
    const Name key = names().make("TestBoundKey_42");
    std::memcpy(engine->props + table->offset + 35 * table->elem_size, &key, sizeof key);
    auto arg_byte = [](uint8_t value) {
        return [value](Property*, uint8_t* dst) { *dst = value; };
    };
    Name bound{};
    CHECK(call(world, engine, "GetAliceKeys", {{arg_byte(1), arg_byte(2)}},
               reinterpret_cast<uint8_t*>(&bound), sizeof bound));
    CHECK(bound == key);
    for (const int index : {0, 32, 33, 65, -34, 66}) {
        uint32_t valid = 0;
        CHECK(call(world, engine, "GetAliceKeyIndex", {{arg_int(index), arg_byte(17), arg_byte(19)}},
            reinterpret_cast<uint8_t*>(&valid), sizeof valid, [&](Function* fn, const uint8_t* parms) {
                CHECK_EQ(parms[member(fn, "nKeyType")->offset], index < 66 ? uint8_t(index / 33) : 17);
                CHECK_EQ(parms[member(fn, "nKeyGroup")->offset], index < 66 ? uint8_t(index % 33) : 19);
            }));
        CHECK_EQ(valid != 0, index < 66);
    }
}

TEST(w1_alice_skeletal_materials_keep_override_or_restore_authored_slots) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AliceGamePawn", nullptr, "MaterialPawn");
    Object* component = f->make("Engine.SkeletalMeshComponent", pawn, "MaterialComponent");
    Object* mesh = f->make("Engine.SkeletalMesh", nullptr, "MaterialMesh");
    Object* user = f->make("Engine.Material", nullptr, "OverrideMaterial");
    Object* authored = f->make("Engine.Material", nullptr, "AuthoredMaterial");
    CHECK(pawn && component && mesh && user && authored);
    if (!pawn || !component || !mesh || !user || !authored) return;
    add_object(pawn, "Components", component);
    world.set_object(component, "SkeletalMesh", mesh);
    add_object(component, "Materials", user);
    add_object(mesh, "Materials", authored);
    const auto first = [&](const char* field) {
        const auto array = get<ScriptArray>(component, field);
        return array.num > 0 ? static_cast<Object**>(array.data)[0] : nullptr;
    };
    CHECK(call(world, pawn, "AutoSetMaterialsForAllSkelComponents", {{arg_bool(false)}}));
    CHECK(first("Materials") == user);
    CHECK(first("OriginalMaterials") == user);
    CHECK(call(world, pawn, "AutoSetMaterialsForAllSkelComponents", {{arg_bool(true)}}));
    CHECK(first("Materials") == authored);
    CHECK(first("OriginalMaterials") == authored);
    world.set_object(component, "SkeletalMesh", nullptr);
    CHECK(call(world, pawn, "AutoSetMaterialsForAllSkelComponents", {{arg_bool(true)}}));
    CHECK(first("Materials") == authored);
    CHECK(first("OriginalMaterials") == nullptr);
}

TEST(w1_dress_native_rejects_an_active_request_before_changing_pending_type) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "LoadingDressPawn");
    CHECK(pawn);
    if (!pawn) return;
    world.set_byte(pawn, "AliceDressLoadStep", 1);
    world.set_byte(pawn, "PendingWonderlandDress", 4);
    int32_t status = 0;
    CHECK(call(world, pawn, "LoadWonderlandDressPackage", {{arg_int(2), arg_bool(true), arg_object(nullptr)}},
               reinterpret_cast<uint8_t*>(&status), sizeof status));
    CHECK_EQ(status, -1);
    CHECK_EQ(world.get_byte(pawn, "PendingWonderlandDress"), 4);
    CHECK_EQ(world.get_byte(pawn, "AliceDressLoadStep"), 1);
}

// --- TV-0025 · W1 grunt visibility and detach notifies -----------------------
namespace {

// Resizes a struct array property and zeroes its rows. Returns the row stride.
uint8_t* struct_rows(Object* o, const char* name, int32_t count, const Struct** type) {
    Property* p = prop(o, name);
    Property* inner = p ? prop_inner(p) : nullptr;
    if (!inner || inner->pk != PropKind::Struct) return nullptr;
    auto& items = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
    const int32_t stride = prop_element_stride(inner);
    array_resize(items, count, stride);
    if (count > 0) std::memset(items.data, 0, size_t(count) * size_t(stride));
    *type = prop_struct_type(inner);
    return static_cast<uint8_t*>(items.data);
}

void put_row_object(Object* o, const char* name, int32_t index, const char* field, Object* value) {
    Property* p = prop(o, name);
    Property* inner = prop_inner(p);
    const Property* f = prop_struct_type(inner)->find_prop(names().make(field));
    auto& items = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
    std::memcpy(static_cast<uint8_t*>(items.data) + size_t(index) * prop_element_stride(inner) + f->offset,
                &value, sizeof value);
}

Object* row_object(Object* o, const char* name, int32_t index, const char* field) {
    Property* p = prop(o, name);
    Property* inner = prop_inner(p);
    const Struct* type = prop_struct_type(inner);
    auto& items = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
    Object* value = nullptr;
    std::memcpy(&value, static_cast<uint8_t*>(items.data) + size_t(index) * prop_element_stride(inner) +
                type->find_prop(names().make(field))->offset, sizeof value);
    return value;
}

struct GruntRig {
    Object* pawn = nullptr;
    std::vector<Object*> attached;
};

// A live grunt with live attached actors. `independent[i]` and
// `requested[i]` seed each actor's bHideIndependent and bHiddenBackup, and
// each actor's bHidden starts at the dependent effective value.
GruntRig grunt_rig(Fixture& f, bool pawn_hidden, std::vector<bool> independent, std::vector<bool> requested,
                   std::vector<bool> effective) {
    World& world = *f.world;
    GruntRig rig;
    rig.pawn = world.spawn(f.lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {}, {}, {}, nullptr, nullptr);
    if (!rig.pawn) return rig;
    put_bool(rig.pawn, "bHidden", pawn_hidden);
    const Struct* type = nullptr;
    struct_rows(rig.pawn, "NPCAttachedActors", int32_t(independent.size()), &type);
    for (size_t i = 0; i < independent.size(); ++i) {
        Object* actor = world.spawn(f.lk.find_class("AliceGame.AliceGameNPCAttachedActor"), nullptr, {}, {}, {},
                                    nullptr, nullptr);
        put_bool(actor, "bHideIndependent", independent[i]);
        put_bool(actor, "bHiddenBackup", requested[i]);
        put_bool(actor, "bHidden", effective[i]);
        put_row_object(rig.pawn, "NPCAttachedActors", int32_t(i), "AttachedActor", actor);
        rig.attached.push_back(actor);
    }
    for (Object* o : rig.attached) put_bool(o, "bNetDirty", false);
    put_bool(rig.pawn, "bNetDirty", false);
    return rig;
}

void destroy_rig(World& world, GruntRig& rig) {
    for (Object* o : rig.attached) world.destroy(o);
    if (rig.pawn) world.destroy(rig.pawn);
}

}  // namespace

TEST(w1_tv0025_spawn_clip_unhides_pawn_and_keeps_independent_oil) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, true, {true, false}, {false, true}, {false, true});
    Object* notify = f->make("AliceGame.AliceAnimNotify_HidePawn", nullptr, "TvSpawnUnhide");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    put_bool(notify, "bHidePawn", false);
    world.set_byte(rig.pawn, "Physics", 0);
    world.set_byte(rig.pawn, "CollisionType", 1);
    CHECK(npc_native_notify(world, rig.pawn, notify));
    CHECK(!get_bool(rig.pawn, "bHidden"));
    CHECK_EQ(world.get_byte(rig.pawn, "Physics"), 0);
    CHECK_EQ(world.get_byte(rig.pawn, "CollisionType"), 1);
    CHECK(!get_bool(rig.attached[0], "bHidden"));
    CHECK(get_bool(rig.attached[1], "bHidden"));
    CHECK(get_bool(rig.pawn, "bNetDirty"));
    CHECK(!get_bool(rig.attached[0], "bNetDirty") && !get_bool(rig.attached[1], "bNetDirty"));
    destroy_rig(world, rig);
}

TEST(w1_sphinx_opcode38_kill_attached_actor_delivers_damage_value_and_enters_dying) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {false}, {false}, {false});
    CHECK(rig.pawn && rig.attached.size() == 1);
    if (!rig.pawn || rig.attached.size() != 1) return;
    Object* attached = rig.attached[0];
    world.set_object(attached, "HostActor", rig.pawn);
    world.set_bool(attached, "bIsAwake", true);
    int32_t hp = 15;
    if (Property* p = world.prop_of(attached, "HP"); p && p->pk == PropKind::Int)
        std::memcpy(attached->props + p->offset, &hp, sizeof hp);
    if (Property* p = world.prop_of(attached, "FullHP"); p && p->pk == PropKind::Int)
        std::memcpy(attached->props + p->offset, &hp, sizeof hp);
    CHECK(!npc_kill_attached_actor(world, rig.pawn, -1));
    CHECK(!npc_kill_attached_actor(world, rig.pawn, 4));
    CHECK(npc_kill_attached_actor(world, rig.pawn, 0));
    int32_t after_hp = -1;
    if (Property* p = world.prop_of(attached, "HP"); p && p->pk == PropKind::Int)
        std::memcpy(&after_hp, attached->props + p->offset, sizeof after_hp);
    CHECK_EQ(after_hp, 0);
    CHECK(world.script_state(attached) && world.script_state(attached)->state &&
          world.script_state(attached)->state->name == names().make("Dying"));
    CHECK(!npc_kill_attached_actor(world, rig.pawn, 0));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_death_default_hides_only_dependent_attachments) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {true, false}, {false, false}, {false, false});
    Object* notify = f->make("AliceGame.AliceAnimNotify_HidePawn", nullptr, "TvDeathHide");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    CHECK(get_bool(notify, "bHidePawn"));  // AliceGame export 243 default.
    world.set_byte(rig.pawn, "Physics", 1);
    CHECK(npc_native_notify(world, rig.pawn, notify));
    CHECK(get_bool(rig.pawn, "bHidden"));
    CHECK_EQ(world.get_byte(rig.pawn, "Physics"), 1);
    CHECK(!get_bool(rig.attached[0], "bHidden"));
    CHECK(get_bool(rig.attached[1], "bHidden"));
    CHECK(get_bool(rig.pawn, "bNetDirty") && get_bool(rig.attached[1], "bNetDirty"));
    CHECK(!get_bool(rig.attached[0], "bNetDirty"));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_hide_notify_missing_owner) {
    Fixture* f = ready();
    if (!f) return;
    Object* notify = f->make("AliceGame.AliceAnimNotify_HidePawn", nullptr, "TvNoOwner");
    CHECK(notify);
    if (!notify) return;
    put_bool(notify, "bHidePawn", false);
    CHECK(npc_native_notify(*f->world, nullptr, notify));
}

TEST(w1_tv0025_spawn_oil_hide_is_independent_of_pawn) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {true}, {false}, {false});
    Object* notify = f->make("AliceGame.AliceAnimNotify_SetHideNPCAttachActor", nullptr, "TvOilHide");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    put(notify, "ActorIndex", int32_t(0));
    CHECK(get_bool(notify, "bHide"));  // AliceGame CDO 287 default.
    put_bool(rig.attached[0], "bIsAwake", true);
    CHECK(npc_native_notify(world, rig.pawn, notify));
    CHECK(get_bool(rig.attached[0], "bHiddenBackup"));
    CHECK(get_bool(rig.attached[0], "bHidden"));
    CHECK(get_bool(rig.attached[0], "bIsAwake"));
    CHECK(!get_bool(rig.pawn, "bHidden"));
    CHECK(get_bool(rig.attached[0], "bNetDirty"));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_dependent_attachment_remembers_unhide_while_pawn_hidden) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, true, {false}, {true}, {true});
    Object* notify = f->make("AliceGame.AliceAnimNotify_SetHideNPCAttachActor", nullptr, "TvRemember");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    put(notify, "ActorIndex", int32_t(0));
    put_bool(notify, "bHide", false);
    CHECK(npc_native_notify(world, rig.pawn, notify));
    CHECK(!get_bool(rig.attached[0], "bHiddenBackup"));
    CHECK(get_bool(rig.attached[0], "bHidden"));
    CHECK(!get_bool(rig.attached[0], "bNetDirty"));
    npc_set_pawn_hidden(world, rig.pawn, false);
    CHECK(!get_bool(rig.attached[0], "bHidden"));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_attached_hide_without_live_actor) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Object* notify = f->make("AliceGame.AliceAnimNotify_SetHideNPCAttachActor", nullptr, "TvNoActor");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    const Struct* type = nullptr;
    CHECK(struct_rows(rig.pawn, "NPCAttachedActors", 1, &type) != nullptr);  // one null entry
    const size_t actors = world.actors().size();
    for (int32_t index : {-1, 0, 1}) {
        put(notify, "ActorIndex", index);
        CHECK(npc_native_notify(world, rig.pawn, notify));
        CHECK(!npc_set_attached_hidden(world, rig.pawn, index, true));
    }
    CHECK_EQ(world.actors().size(), actors);
    CHECK(!get_bool(rig.pawn, "bNetDirty"));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_death_detach_transfers_live_mesh) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Class* mesh_class = f->lk.find_class("Engine.SkeletalMeshComponent");
    Object* drop = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(rig.pawn && mesh_class && drop);
    if (!rig.pawn || !mesh_class || !drop) return;
    Object* meshes[3];
    const Struct* type = nullptr;
    struct_rows(rig.pawn, "NPCAttachmentComponentsArray", 3, &type);
    for (int i = 0; i < 3; ++i) {
        meshes[i] = f->vm->new_object(mesh_class, rig.pawn, Name{});
        put_row_object(rig.pawn, "NPCAttachmentComponentsArray", i, "CurrentAttachmentMeshComponent", meshes[i]);
        add_object(rig.pawn, "Components", meshes[i]);
        world.set_object(meshes[i], "Owner", rig.pawn);
    }
    world.set_byte(rig.pawn, "Physics", 1);
    CHECK(npc_unattach_component(world, rig.pawn, 1, drop));
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 1, "CurrentAttachmentMeshComponent") == nullptr);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 1, "CurrentDropActor") == drop);
    CHECK(get<Object*>(drop, "SkelComp") == meshes[1]);
    CHECK(world.get_object(meshes[1], "Owner") == drop);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 2, "CurrentAttachmentMeshComponent") == meshes[2]);
    CHECK_EQ(world.get_byte(rig.pawn, "Physics"), 1);
    struct_rows(rig.pawn, "NPCAttachmentComponentsArray", 0, &type);
    world.destroy(drop);
    destroy_rig(world, rig);
}

TEST(w1_tv0025_detach_invalid_or_empty_slots) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Class* mesh_class = f->lk.find_class("Engine.SkeletalMeshComponent");
    Object* notify = f->make("AliceGame.AliceAnimNotify_UnattachNPCComponent", nullptr, "TvDetachInvalid");
    CHECK(rig.pawn && mesh_class && notify);
    if (!rig.pawn || !mesh_class || !notify) return;
    const Struct* type = nullptr;
    struct_rows(rig.pawn, "NPCAttachmentComponentsArray", 3, &type);
    Object* body = f->vm->new_object(mesh_class, rig.pawn, Name{});
    Object* part2 = f->vm->new_object(mesh_class, rig.pawn, Name{});
    put_row_object(rig.pawn, "NPCAttachmentComponentsArray", 0, "CurrentAttachmentMeshComponent", body);
    put_row_object(rig.pawn, "NPCAttachmentComponentsArray", 2, "CurrentAttachmentMeshComponent", part2);
    const size_t actors = world.actors().size();
    for (int32_t index : {-1, 3, 1}) {
        put(notify, "ComponentIndex", index);
        CHECK(npc_native_notify(world, rig.pawn, notify));
    }
    CHECK_EQ(world.actors().size(), actors);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 0, "CurrentAttachmentMeshComponent") == body);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 1, "CurrentDropActor") == nullptr);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 2, "CurrentAttachmentMeshComponent") == part2);
    struct_rows(rig.pawn, "NPCAttachmentComponentsArray", 0, &type);
    destroy_rig(world, rig);
}

// TV-0025 bad-actor-bad-config-and-missing-node-advance: every skip path
// leaves the attached actor's animation alone and spawns nothing.
TEST(w1_tv0025_attached_anim_skips_without_spawning) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {true}, {false}, {false});
    CHECK(rig.pawn && rig.attached.size() == 1);
    if (!rig.pawn || rig.attached.size() != 1) return;
    const Struct* type = nullptr;
    CHECK(struct_rows(rig.attached[0], "AnimationParaConfigs", 4, &type) != nullptr);
    const size_t actors = world.actors().size();
    CHECK(npc_play_attached_anim(world, rig.pawn, -1, 0) == AttachedAnim::NoActor);
    CHECK(npc_play_attached_anim(world, rig.pawn, 1, 0) == AttachedAnim::NoActor);
    CHECK(npc_play_attached_anim(world, rig.pawn, 0, -1) == AttachedAnim::BadIndex);
    CHECK(npc_play_attached_anim(world, rig.pawn, 0, 4) == AttachedAnim::BadIndex);
    CHECK(npc_play_attached_anim(world, rig.pawn, 0, 0) == AttachedAnim::NoNode);  // no cached node
    Object* dead = rig.attached[0];
    world.destroy(dead);
    CHECK(npc_play_attached_anim(world, rig.pawn, 0, 0) == AttachedAnim::NoActor);
    CHECK(world.actors().size() <= actors);
    rig.attached.clear();
    destroy_rig(world, rig);
}

// --- TV-0025-wave2 receivers ------------------------------------------------
TEST(w1_tv0025_strikeback_effect_flags_pack_and_clear) {
    const uint32_t node = 0x80000000u | 1u << 29 | 1u << 27 | 1u << 25;
    CHECK_EQ(no_damage_effect_word(0x80000005u, node), 0xDC000005u);
    CHECK_EQ(no_damage_effect_word(0xDC000005u, 0u), 0x80000005u);
}

// TV-0027 opcode-19-single-source-bits and the pawn side of
// authored-opcode-19-instances: the repack reads node bits 29, 28, 27, 27, 25
// (never 30 or 26) into pawn bits 30..26 and keeps the unrelated pawn bits.
TEST(w1_tv0027_opcode_19_reads_the_retail_source_bits) {
    const uint32_t prior = 0x7C000402u;
    const uint32_t nodes[] = {0xC0000000u, 0xA0000000u, 0x90000000u, 0x88000000u, 0x84000000u, 0x82000000u};
    const uint32_t policy[] = {0x00000000u, 0x40000000u, 0x20000000u, 0x18000000u, 0x00000000u, 0x04000000u};
    for (int i = 0; i < 6; ++i) {
        const uint32_t word = no_damage_effect_word(prior, nodes[i]);
        CHECK_EQ(word & 0x7C000000u, policy[i]);
        CHECK_EQ(word & ~0x7C000000u, 0x00000402u);
    }
    CHECK_EQ(no_damage_effect_word(prior, 0xFC000000u), 0x78000402u);  // node 2261
    CHECK_EQ(no_damage_effect_word(prior, 0x7C000000u), 0x00000402u);  // node 2262
}

// Action 19 through the pawn adapter on the retail word layouts: the node's
// Block flags sit at bits 30..26 (MSB-first, after the master at 31), so the
// repack's reads of 29, 28, 27, 27 and 25 route HobbyHorse to the VorpalBlade
// skip, EyeStaff to HobbyHorse, TeapotCannon to EyeStaff and to itself, and
// nothing to NPCProject. A clear master clears all five; the pawn's other
// bools keep their values in both cases.
TEST(w1_tv0025_no_damage_effect_adapter_maps_block_flags) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    CHECK(rig.pawn);
    if (!rig.pawn) return;
    const char* skip[] = {"bSkipEffectWhenVBDamaged", "bSkipEffectWhenHHDamaged", "bSkipEffectWhenESDamaged",
                          "bSkipEffectWhenTCDamaged", "bSkipEffectWhenNPCProjectDamaged"};
    put_bool(rig.pawn, "EnableInjuredState", true);
    put_bool(rig.pawn, "bDamageAllowPlayInNotify", true);
    npc_set_no_damage_effect(world, rig.pawn, true, true, false, true, false, true);
    const bool first[] = {false, true, false, false, false};
    for (int i = 0; i < 5; ++i) CHECK_EQ(get_bool(rig.pawn, skip[i]), first[i]);
    npc_set_no_damage_effect(world, rig.pawn, true, false, true, false, true, false);
    const bool second[] = {true, false, true, true, false};
    for (int i = 0; i < 5; ++i) CHECK_EQ(get_bool(rig.pawn, skip[i]), second[i]);
    npc_set_no_damage_effect(world, rig.pawn, true, true, true, true, true, true);
    const bool all[] = {true, true, true, true, false};
    for (int i = 0; i < 5; ++i) CHECK_EQ(get_bool(rig.pawn, skip[i]), all[i]);
    npc_set_no_damage_effect(world, rig.pawn, false, true, true, true, true, true);
    for (const char* flag : skip) CHECK(!get_bool(rig.pawn, flag));
    CHECK(get_bool(rig.pawn, "EnableInjuredState"));
    CHECK(get_bool(rig.pawn, "bDamageAllowPlayInNotify"));
    destroy_rig(world, rig);
}

// TV-0026-sphinx head-look cases. GetLookatPawn returns the brain's current
// enemy whatever its distance or visibility, writes nothing to the brain, and
// returns None when the pawn, entity, Sphinx brain or enemy is missing.
TEST(w1_tv0026_head_look_reuses_current_enemy_or_returns_none) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* ctrl = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestLookCtrl");
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    GruntRig alice = grunt_rig(*f, false, {}, {}, {});
    GruntRig other = grunt_rig(*f, false, {}, {}, {});
    CHECK(ctrl && rig.pawn && alice.pawn && other.pawn);
    if (!ctrl || !rig.pawn || !alice.pawn || !other.pawn) return;
    auto look = [&] {
        Object* result = other.pawn;
        CHECK(call(w, ctrl, "GetLookatPawn", {}, reinterpret_cast<uint8_t*>(&result), sizeof result));
        return result;
    };
    put(ctrl, "Pawn", rig.pawn);
    put(rig.pawn, "Controller", ctrl);
    put(other.pawn, "Location", Vec3{10, 0, 0});
    put(alice.pawn, "Location", Vec3{9000, 0, 0});
    put_bool(alice.pawn, "bHidden", true);
    KynapseBrain brain{true, 2, true};
    brain.enemy = alice.pawn;
    kynapse_cache_entity(ctrl, KynapseEntity{true, brain, rig.pawn});
    CHECK(look() == alice.pawn);
    CHECK(kynapse_entity(ctrl)->brain.enemy == alice.pawn);
    CHECK_EQ(kynapse_entity(ctrl)->brain.state, 2);
    CHECK(kynapse_entity(ctrl)->brain.active);

    // StartLookatAlice passes the getter's result to SetHeadTrackActor; the
    // call no longer stops on a missing native. (The rig has no head control,
    // so SetHeadTrackActor returns early.)
    const auto errors = [&] {
        int total = 0;
        for (const auto& entry : w.event_errors()) total += entry.second;
        return total;
    };
    const int before = errors();
    CHECK(w.event(rig.pawn, "StartLookatAlice"));
    CHECK_EQ(errors(), before);

    put<Object*>(ctrl, "Pawn", nullptr);
    CHECK(look() == nullptr);  // not possessed
    put(ctrl, "Pawn", rig.pawn);
    kynapse_clear_entity(ctrl);
    CHECK(look() == nullptr);  // no entity
    kynapse_cache_entity(ctrl, KynapseEntity{false, KynapseBrain{}, rig.pawn});
    CHECK(look() == nullptr);  // entity without a brain
    brain.compatible = false;
    kynapse_cache_entity(ctrl, KynapseEntity{true, brain, rig.pawn});
    CHECK(look() == nullptr);  // not a Sphinx brain
    brain.compatible = true;
    brain.enemy = nullptr;
    kynapse_cache_entity(ctrl, KynapseEntity{true, brain, rig.pawn});
    CHECK(look() == nullptr);  // empty enemy slot
    kynapse_clear_entity(ctrl);
    put<Object*>(rig.pawn, "Controller", nullptr);
    destroy_rig(w, rig);
    destroy_rig(w, alice);
    destroy_rig(w, other);
}

// Row `index` of a struct array (or of a nested struct-array field when
// `parent` is given), resized to at least index + 1 rows.
uint8_t* grow_row(uint8_t* base, const Property* array, int32_t index, const Struct** type) {
    Property* inner = prop_inner(const_cast<Property*>(array));
    auto& items = *reinterpret_cast<ScriptArray*>(base + array->offset);
    const int32_t stride = prop_element_stride(inner);
    if (items.num <= index) {
        const int32_t old = items.num;
        array_resize(items, index + 1, stride);
        std::memset(static_cast<uint8_t*>(items.data) + size_t(old) * stride, 0, size_t(index + 1 - old) * stride);
    }
    *type = prop_struct_type(inner);
    return static_cast<uint8_t*>(items.data) + size_t(index) * stride;
}

template <typename T>
void put_field(const Struct* type, uint8_t* data, const char* name, const T& value) {
    if (const Property* f = type->find_prop(names().make(name))) {
        if (f->pk == PropKind::Bool) bool_set(const_cast<Property*>(f), data + f->offset, bool(value));
        else std::memcpy(data + f->offset, &value, sizeof value);
    }
}

template <typename T>
T get_field(const Struct* type, const uint8_t* data, const char* name) {
    T value{};
    if (const Property* f = type->find_prop(names().make(name))) std::memcpy(&value, data + f->offset, sizeof value);
    return value;
}

// A grunt whose NPCAttachmentComponentsArray[1] holds `mesh` with three
// skeletal-mesh options, option `variant` selected, and the given clocks.
struct DropRig {
    GruntRig rig;
    Object* mesh = nullptr;
    Object* assets[3]{};
    const Struct* type = nullptr;
    uint8_t* slot = nullptr;
};

DropRig drop_rig(Fixture& f, int32_t variant, float ragdoll, float fade, bool alpha) {
    DropRig d;
    d.rig = grunt_rig(f, false, {}, {}, {});
    if (!d.rig.pawn) return d;
    d.mesh = f.vm->new_object(f.lk.find_class("Engine.SkeletalMeshComponent"), d.rig.pawn, Name{});
    const Property* slots = prop(d.rig.pawn, "NPCAttachmentComponentsArray");
    d.slot = grow_row(d.rig.pawn->props, slots, 1, &d.type);
    for (int i = 0; i < 3; ++i) {
        const Struct* option_type = nullptr;
        uint8_t* option = grow_row(d.slot, d.type->find_prop(names().make("ComponentSkeletalMeshArray")), i, &option_type);
        d.assets[i] = f.make("Engine.PhysicsAsset", nullptr, ("TestDropAsset" + std::to_string(i)).c_str());
        put_field(option_type, option, "RagdollPhysicsAsset", d.assets[i]);
    }
    put_field(d.type, d.slot, "CurrentAttachmentMeshComponent", d.mesh);
    put_field(d.type, d.slot, "CurrentAttachmentMeshComponentIndex", variant);
    put_field(d.type, d.slot, "RagdollTime", ragdoll);
    put_field(d.type, d.slot, "FadeOutTime", fade);
    put_field(d.type, d.slot, "FadeOutAlpha", alpha);
    add_object(d.rig.pawn, "Components", d.mesh);
    f.world->set_object(d.mesh, "Owner", d.rig.pawn);
    return d;
}

// TV-0026-drop usual-clip-drops-head-then-selected-pipes: the authored VoT_05
// head and pipe rows. Reads pawn export 80 of the cooked NPC package.
TEST(w1_tv0026_drop_rows_match_the_vot05_pawn) {
    const char* dir = std::getenv("AMR_PACKAGE_DIR");
    const std::string npc = dir ? std::string(dir) + "/Chapter1_W1_VoT_05_NPC.upk" : std::string();
    std::FILE* probe = npc.empty() ? nullptr : std::fopen(npc.c_str(), "rb");
    if (!probe || skip_if_no_data()) {
        if (probe) std::fclose(probe);
        amrtest::skip("no Chapter1_W1_VoT_05_NPC under AMR_PACKAGE_DIR");
        return;
    }
    std::fclose(probe);
    Linker lk;
    for (const char* n : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"}) {
        std::string err;
        lk.add_package(Package::load_file(std::string(kDataDir) + "/" + n + ".upk", &err));
    }
    std::string err;
    auto package = Package::load_file(npc, &err);
    CHECK(package != nullptr);
    if (!package) return;
    lk.add_package(std::move(package));
    lk.link();
    InstanceStats stats;
    instantiate_all(lk, &stats);
    Object* pawn = nullptr;
    for (Object* o : lk.objects())
        if (o && o->package && o->package->name() == "Chapter1_W1_VoT_05_NPC" && o->export_index == 79) pawn = o;
    CHECK(pawn && pawn->props);
    if (!pawn || !pawn->props) return;
    auto export_number = [](Object* o) { return o ? o->export_index + 1 : 0; };
    const Property* slots = prop(pawn, "NPCAttachmentComponentsArray");
    CHECK(slots != nullptr);
    if (!slots) return;
    // The live clocks start idle, so the pawn tick does nothing before a detach.
    const int32_t rows = reinterpret_cast<ScriptArray*>(pawn->props + slots->offset)->num;
    CHECK(rows >= 3);
    for (int s = 0; s < rows; ++s) {
        const Struct* type = nullptr;
        uint8_t* slot = grow_row(pawn->props, slots, s, &type);
        CHECK_EQ(get_field<float>(type, slot, "LeftRagdollTime"), 0.f);
        CHECK_EQ(get_field<float>(type, slot, "LeftFadeOutTime"), 0.f);
    }
    const int32_t meshes[2][3] = {{1825, 0, 0}, {1826, 1827, 1828}};
    const int32_t assets[2] = {1520, 1523};
    for (int s = 1; s <= 2; ++s) {
        const Struct* type = nullptr;
        uint8_t* slot = grow_row(pawn->props, slots, s, &type);
        CHECK_EQ(get_field<float>(type, slot, "RagdollTime"), 4.f);
        CHECK_EQ(get_field<float>(type, slot, "FadeOutTime"), 1.f);
        CHECK_EQ(get_field<float>(type, slot, "ScaleValue"), 1.f);
        CHECK_EQ(int(get_field<uint8_t>(type, slot, "NPCAttachmentComponentAttachType")), 0);  // ParentAttach
        const Property* alpha = type->find_prop(names().make("FadeOutAlpha"));
        const Property* duplicate = type->find_prop(names().make("FadeOutMaterialUseDuplicate"));
        CHECK(alpha && bool_get(const_cast<Property*>(alpha), slot + alpha->offset));
        CHECK(duplicate && !bool_get(const_cast<Property*>(duplicate), slot + duplicate->offset));
        const Property* options = type->find_prop(names().make("ComponentSkeletalMeshArray"));
        const int32_t count = reinterpret_cast<ScriptArray*>(slot + options->offset)->num;
        CHECK_EQ(count, s == 1 ? 1 : 3);
        for (int i = 0; i < count && i < 3; ++i) {
            const Struct* option_type = nullptr;
            uint8_t* option = grow_row(slot, options, i, &option_type);
            CHECK_EQ(export_number(get_field<Object*>(option_type, option, "ComponentSkeletalMesh")), meshes[s - 1][i]);
            CHECK_EQ(export_number(get_field<Object*>(option_type, option, "RagdollPhysicsAsset")), assets[s - 1]);
        }
    }
}

// TV-0026-drop transfer: the selected variant's asset, PHYS_RigidBody after
// PHYS_Falling, weight 1, DeadPawn channel, the authored ragdoll clock and no
// change to the pawn's own physics. A zero ragdoll time uses 2 s.
TEST(w1_tv0026_drop_transfer_plays_ragdoll_with_selected_asset) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (float ragdoll : {4.f, 0.f}) {
        DropRig d = drop_rig(*f, 1, ragdoll, 1.f, true);
        Object* drop = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
        CHECK(d.rig.pawn && d.mesh && drop);
        if (!d.rig.pawn || !d.mesh || !drop) return;
        world.set_byte(d.rig.pawn, "Physics", 1);
        CHECK(npc_attachment_ragdoll_asset(world, d.rig.pawn, 1) == d.assets[1]);
        CHECK(npc_unattach_component(world, d.rig.pawn, 1, drop));
        CHECK_EQ(world.get_byte(drop, "Physics"), 10);
        CHECK(get<Object*>(drop, "SkelComp") == d.mesh);
        CHECK(world.get_object(d.mesh, "PhysicsAsset") == d.assets[1]);
        CHECK_EQ(world.get_float(d.mesh, "PhysicsWeight"), 1.f);
        CHECK_EQ(world.get_byte(d.mesh, "RBChannel"), 16);
        CHECK(world.get_bool(drop, "bCollideActors"));
        CHECK(!world.get_bool(drop, "bBlockActors"));
        CHECK_EQ(get_field<float>(d.type, d.slot, "LeftRagdollTime"), ragdoll > 0 ? 4.f : 2.f);
        CHECK_EQ(world.get_byte(d.rig.pawn, "Physics"), 1);
        world.destroy(drop);
        destroy_rig(world, d.rig);
    }
}

// TV-0026-drop zero-authored-clock-fallbacks and
// fade-is-decremented-in-its-starting-tick.
TEST(w1_tv0026_drop_fade_starts_and_counts_down_in_one_tick) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (float authored : {1.f, 0.f}) {
        DropRig d = drop_rig(*f, 0, 4.f, authored, true);
        Object* drop = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
        CHECK(d.rig.pawn && drop);
        if (!d.rig.pawn || !drop) return;
        CHECK(npc_unattach_component(world, d.rig.pawn, 1, drop));
        put_field(d.type, d.slot, "LeftRagdollTime", 0.125f);
        npc_tick_unattached_components(world, d.rig.pawn, 0.125f);
        const float fade = authored > 0 ? 1.f : 3.f;
        CHECK_EQ(get_field<float>(d.type, d.slot, "LeftRagdollTime"), -1.f);
        CHECK_EQ(get_field<float>(d.type, d.slot, "LeftFadeOutTime"), fade - 0.125f);
        CHECK(world.get_bool(d.mesh, "bForceTranslucency"));
        CHECK_EQ(world.get_float(d.mesh, "ForceTranslucencyTargetAlpha"), 0.f);
        CHECK_EQ(world.get_float(d.mesh, "ForceTranslucencyBlendTime"), fade);
        CHECK_EQ(world.get_float(drop, "LifeSpan"), 0.f);
        world.destroy(drop);
        destroy_rig(world, d.rig);
    }
}

// TV-0026-drop cosmetic-drop-expiry-spares-grunt-lifespan: every expiring
// slot gives its drop 0.1 s; only slot 0 also gives the pawn 1 s.
TEST(w1_tv0026_drop_expiry_sets_lifespans_by_slot) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (int s = 0; s < 3; ++s) {
        GruntRig rig = grunt_rig(*f, false, {}, {}, {});
        Object* drop = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
        CHECK(rig.pawn && drop);
        if (!rig.pawn || !drop) return;
        const Struct* type = nullptr;
        uint8_t* slot = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), s, &type);
        put_field(type, slot, "LeftRagdollTime", -1.f);
        put_field(type, slot, "LeftFadeOutTime", 0.125f);
        put_field(type, slot, "CurrentDropActor", drop);
        world.set_float(rig.pawn, "LifeSpan", 0.f);
        npc_tick_unattached_components(world, rig.pawn, 0.125f);
        CHECK_EQ(world.get_float(drop, "LifeSpan"), 0.1f);
        CHECK_EQ(world.get_float(rig.pawn, "LifeSpan"), s == 0 ? 1.f : 0.f);
        world.destroy(drop);
        destroy_rig(world, rig);
    }
}

// TV-0026-drop forced-alpha-uses-positive-render-delta-and-clamps.
TEST(w1_tv0026_forced_alpha_uses_positive_delta_and_clamps) {
    const float deltas[] = {0.f, -0.125f, 0.125f, 1.f};
    const float alphas[] = {0.75f, 0.75f, 0.625f, 0.f};
    const bool culled[] = {false, false, false, true};
    for (int i = 0; i < 4; ++i) {
        const float alpha = force_translucency_alpha(0.75f, -1.f, 0.f, deltas[i]);
        CHECK_EQ(alpha, alphas[i]);
        CHECK_EQ(force_translucency_culled(alpha), culled[i]);
    }
}

// TV-0027 force-alpha-rates: the proxy's signed rate, live alpha, target and
// fade lane after each accepted request.
TEST(w1_tv0027_force_alpha_rates) {
    struct Case { bool enable; float current, alpha, duration; float rate, live, target; bool fade; };
    const Case cases[] = {
        {true, 1.f, 0.f, 1.f, -1.f, 1.f, 0.f, true},
        {true, .25f, 0.f, .5f, -.5f, .25f, 0.f, true},
        {false, .25f, 0.f, .5f, 1.5f, .25f, 1.f, true},
        {true, .75f, .25f, 0.f, 0.f, .25f, .25f, true},
        {false, .25f, 0.f, 0.f, 0.f, 1.f, 1.f, false},
        {false, 1.f, 0.f, 1.f, 0.f, 1.f, 1.f, false},
    };
    for (const Case& c : cases) {
        const auto proxy = force_translucency_proxy(c.enable, c.current, c.enable ? c.alpha : 1.f, c.duration);
        CHECK_EQ(proxy.rate, c.rate);
        CHECK_EQ(proxy.current, c.live);
        CHECK_EQ(proxy.target, c.target);
        CHECK_EQ(proxy.fade, c.fade);
    }
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* owner = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
    Object* mesh = f->vm->new_object(f->lk.find_class("Engine.SkeletalMeshComponent"), owner, Name{});
    CHECK(owner && mesh);
    if (!owner || !mesh) return;
    world.set_float(mesh, "ForceTranslucencyAlpha", .25f);
    CHECK(!primitive_enable_force_translucency(world, mesh, false, 0.f, .5f, 0, false));  // already disabled
    CHECK(!primitive_enable_force_translucency(world, mesh, true, 0.f, .5f, 0, false));   // no owner
    world.set_object(mesh, "Owner", owner);
    CHECK(primitive_enable_force_translucency(world, mesh, true, 0.f, .5f, 3, false));
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyBlendSpeed"), -.5f);
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyTargetAlpha"), 0.f);
    CHECK(primitive_enable_force_translucency(world, mesh, false, 0.f, .5f, 0, false));
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyTargetAlpha"), 1.f);
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyBlendSpeed"), 1.5f);
    world.destroy(owner);
}

// TV-0027 force-alpha-repeated-enable: an enable while enabled is refused and
// keeps the earlier target and duration.
TEST(w1_tv0027_force_alpha_repeated_enable_is_refused) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* owner = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
    Object* mesh = f->vm->new_object(f->lk.find_class("Engine.SkeletalMeshComponent"), owner, Name{});
    CHECK(owner && mesh);
    if (!owner || !mesh) return;
    world.set_object(mesh, "Owner", owner);
    put_bool(mesh, "bForceTranslucency", true);
    world.set_float(mesh, "ForceTranslucencyTargetAlpha", .25f);
    world.set_float(mesh, "ForceTranslucencyBlendTime", 1.f);
    CHECK(!primitive_enable_force_translucency(world, mesh, true, .75f, 2.f, 0, false));
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyTargetAlpha"), .25f);
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyBlendTime"), 1.f);
    world.destroy(owner);
}

// TV-0027 pawn-physics-before-detached-clock, ...-parent-false-... and
// pawn-early-return-skips-detached-clock, through one world tick: the
// detached clock runs after the parent's LifeSpan update with the original
// delta (its slot-0 expiry write of 1 s survives the tick), and bPauseTick
// skips the parent and the clock.
TEST(w1_tv0027_detached_clock_runs_after_the_parent_tick) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (bool paused : {false, true}) {
        GruntRig rig = grunt_rig(*f, false, {}, {}, {});
        CHECK(rig.pawn);
        if (!rig.pawn) return;
        const Struct* type = nullptr;
        uint8_t* slot = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 0, &type);
        put_field(type, slot, "LeftRagdollTime", -1.f);
        put_field(type, slot, "LeftFadeOutTime", 0.1f);
        uint8_t* other = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 1, &type);
        slot = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 0, &type);
        put_field(type, other, "LeftRagdollTime", 1.f);
        world.set_float(rig.pawn, "LifeSpan", 5.f);
        put_bool(rig.pawn, "bPauseTick", paused);
        world.tick(0.125f);
        CHECK(world.is_live(rig.pawn));
        if (!world.is_live(rig.pawn)) continue;
        slot = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 0, &type);
        other = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 1, &type);
        CHECK_EQ(world.get_float(rig.pawn, "LifeSpan"), paused ? 5.f : 1.f);
        CHECK_EQ(get_field<float>(type, other, "LeftRagdollTime"), paused ? 1.f : 0.875f);
        CHECK_EQ(get_field<float>(type, slot, "LeftFadeOutTime"), paused ? 0.1f : 0.1f - 0.125f);
        destroy_rig(world, rig);
    }
}

// APawn::CalcVelocity root motion (reference UnPhysic.cpp): in RMM_Accel, once
// the mesh's PreviousRMM is not RMM_Ignore, the accumulated world root delta
// over dt is the velocity, input acceleration is ignored and the delta is
// consumed. With PreviousRMM still RMM_Ignore the regular velocity runs.
TEST(w1_root_motion_accel_drives_walking_velocity) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Object* mesh = rig.pawn ? get<Object*>(rig.pawn, "Mesh") : nullptr;
    CHECK(rig.pawn && mesh);
    if (!rig.pawn || !mesh) return;
    const Property* atom = prop(mesh, "RootMotionDelta");
    const Struct* type = atom ? prop_struct_type(const_cast<Property*>(atom)) : nullptr;
    const Property* translation = type ? type->find_prop(names().make("Translation")) : nullptr;
    CHECK(translation);
    if (!translation) return;
    auto set_delta = [&](Vec3 v) { std::memcpy(mesh->props + atom->offset + translation->offset, &v, sizeof v); };
    auto delta = [&] {
        Vec3 v{};
        std::memcpy(&v, mesh->props + atom->offset + translation->offset, sizeof v);
        return v;
    };
    for (bool previous_ignore : {false, true}) {
        world.set_byte(rig.pawn, "Physics", 1);
        world.set_vec(rig.pawn, "Location", {0, 0, 100});
        world.set_vec(rig.pawn, "Velocity", {0, 0, 0});
        world.set_vec(rig.pawn, "Acceleration", {0, 2048, 0});
        world.set_float(rig.pawn, "GroundSpeed", 400.f);
        world.set_float(rig.pawn, "AccelRate", 2048.f);
        world.set_byte(mesh, "RootMotionMode", 3);
        world.set_byte(mesh, "PreviousRMM", previous_ignore ? 2 : 3);
        set_delta({5, 0, 0});
        tick_pawn(world, rig.pawn, 0.1f);
        const Vec3 v = world.get_vec(rig.pawn, "Velocity");
        if (previous_ignore) {
            CHECK(v.y > 1.f);  // input acceleration, regular velocity
            CHECK_EQ(delta().x, 5.f);
        } else {
            CHECK_NEAR(v.x, 50.f, 1e-3);
            CHECK_NEAR(v.y, 0.f, 1e-3);
            CHECK_EQ(delta().x, 0.f);
            CHECK_NEAR(world.get_vec(rig.pawn, "Acceleration").x, 500.f, 1e-2);
        }
    }
    world.set_byte(mesh, "RootMotionMode", 0);
    destroy_rig(world, rig);
}

// SPEC-W1-vorpal-slide-and-pose: SK_AliceW sets bUseRefBoxBone, so root
// motion uses RefBox (bone 1, a sibling of Bip01 under Root), not bone 0.
TEST(w1_root_motion_uses_the_refbox_bone_on_alice) {
    Fixture* f = ready();
    if (!f) return;
    Object* mesh = alice_export(*f, 41613);
    CHECK(mesh);
    if (!mesh) return;
    SkelMesh skel;
    std::string error;
    CHECK(load_skeletal_mesh(f->lk, mesh, &skel, &error));
    CHECK(skel.root_motion_bone > 0 && size_t(skel.root_motion_bone) < skel.bones.size());
    if (skel.root_motion_bone > 0 && size_t(skel.root_motion_bone) < skel.bones.size()) {
        CHECK(skel.bones[size_t(skel.root_motion_bone)].name == "RefBox");
        CHECK_EQ(skel.bones[size_t(skel.root_motion_bone)].parent, 0);
    }
}

// TV-0032 area-records-candidate-only, area-rejects-yaw-at-boundary and
// area-accepts-inclusive-distance (export 17317: 200 UU, 8192/8192): yaw
// and pitch thresholds are exclusive, the distance is inclusive.
TEST(w1_tv0032_prediction_cone) {
    const Rot3 cone{8192, 8192, 0};
    const double r = 8191.0 * 3.14159265358979323846 / 32768.0;
    CHECK(melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {float(180 * std::cos(r)), float(180 * std::sin(r)), 0}, 200.f, cone));
    const double edge = 8192.0 * 3.14159265358979323846 / 32768.0;
    CHECK(!melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {float(180 * std::cos(edge)), float(180 * std::sin(edge)), 0}, 200.f, cone));
    CHECK(melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {200, 0, 0}, 200.f, cone));
    CHECK(!melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {200.5f, 0, 0}, 200.f, cone));
    CHECK(melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {0, 0, 0}, 200.f, cone));  // below 0.0001
    // The wielder's rotation is subtracted.
    CHECK(melee_prediction_cone({0, 0, 0}, {0, 16384, 0}, {0, 180, 0}, 200.f, cone));
}

// TV-0032 slomo-* admission cases.
TEST(w1_tv0032_slomo_admission) {
    CHECK(melee_slomo_admitted(2, true, false, true, true, false));    // death, authored
    CHECK(!melee_slomo_admitted(2, true, false, true, true, true));    // secondary bit vetoes
    CHECK(!melee_slomo_admitted(2, false, false, true, true, false));  // global gate vetoes
    CHECK(!melee_slomo_admitted(1, true, false, true, true, false));   // area success required
    CHECK(melee_slomo_admitted(1, false, true, false, false, false));  // area freeze
    CHECK(melee_slomo_admitted(0, false, false, false, false, false));
    CHECK(!melee_slomo_admitted(3, true, true, true, true, false));
}

TEST(w1_tv0025_toggle_actor_deactivate_retains_instance_and_hp) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {true}, {false}, {false});
    CHECK(rig.pawn && rig.attached.size() == 1);
    if (!rig.pawn || rig.attached.size() != 1) return;
    Object* oil = rig.attached[0];
    put(oil, "HP", int32_t(800));
    put(oil, "FullHP", int32_t(1000));
    put(oil, "LockOnSocketIndex", int32_t(-1));
    put_bool(oil, "bIsAwake", true);
    const size_t actors = world.actors().size();
    CHECK(npc_toggle_attached_actor(world, rig.pawn, 0, false, -1) == oil);
    CHECK(row_object(rig.pawn, "NPCAttachedActors", 0, "AttachedActor") == oil);
    CHECK_EQ(get<int32_t>(oil, "HP"), 800);
    CHECK_EQ(get<int32_t>(oil, "FullHP"), 1000);
    CHECK(!get_bool(oil, "bIsAwake"));
    CHECK(!get_bool(oil, "bHidden"));
    CHECK_EQ(world.actors().size(), actors);
    destroy_rig(world, rig);
}

TEST(w1_tv0025_toggle_actor_activates_and_sets_both_hp_fields) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Object* archetype = f->make("AliceGame.AliceGameNPCAttachedActor", nullptr, "TvOilArchetype");
    CHECK(rig.pawn && archetype);
    if (!rig.pawn || !archetype) return;
    const Struct* type = nullptr;
    struct_rows(rig.pawn, "NPCAttachedActors", 1, &type);
    put_row_object(rig.pawn, "NPCAttachedActors", 0, "AttachedActorArcheType", archetype);
    const size_t actors = world.actors().size();
    Object* oil = npc_toggle_attached_actor(world, rig.pawn, 0, true, 1000);
    CHECK(oil != nullptr);
    if (!oil) return;
    CHECK_EQ(world.actors().size(), actors + 1);
    CHECK(row_object(rig.pawn, "NPCAttachedActors", 0, "AttachedActor") == oil);
    CHECK(get_bool(oil, "bIsAwake"));
    CHECK_EQ(get<int32_t>(oil, "HP"), 1000);
    CHECK_EQ(get<int32_t>(oil, "FullHP"), 1000);
    CHECK(world.get_object(oil, "HostActor") == rig.pawn);
    // HP -1 on a later activation preserves both fields.
    CHECK(npc_toggle_attached_actor(world, rig.pawn, 0, true, -1) == oil);
    CHECK_EQ(world.actors().size(), actors + 1);
    CHECK_EQ(get<int32_t>(oil, "HP"), 1000);
    rig.attached.push_back(oil);
    destroy_rig(world, rig);
}

TEST(w1_tv0025_target_enable_has_signed_array_bounds) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    CHECK(rig.pawn);
    if (!rig.pawn) return;
    Property* info = prop(rig.pawn, "LockOnInfo");
    Struct* info_type = info ? prop_struct_type(info) : nullptr;
    Property* sockets = info_type ? info_type->find_prop(names().make("TargetSockets")) : nullptr;
    CHECK(sockets && sockets->pk == PropKind::Array);
    if (!sockets) return;
    Property* inner = prop_inner(sockets);
    Struct* socket_type = prop_struct_type(inner);
    Property* enable = socket_type->find_prop(names().make("bEnable"));
    auto& items = *reinterpret_cast<ScriptArray*>(rig.pawn->props + info->offset + sockets->offset);
    const int32_t stride = prop_element_stride(inner);
    auto state = [&](int i) { return bool_get(enable, static_cast<uint8_t*>(items.data) + size_t(i) * stride + enable->offset); };
    for (int32_t index : {-1, 0, 2}) {
        array_resize(items, 2, stride);
        std::memset(items.data, 0, size_t(2 * stride));
        CHECK(npc_lock_targets_set(world, rig.pawn, index, true));
        CHECK_EQ(state(0), index == 0);
        CHECK(!state(1));
    }
    array_resize(items, 0, stride);
    destroy_rig(world, rig);
}

// TV-0030-vot08. Exercise the reflected native so the test also checks the
// cooked class-array layout and the native parameter and return types.
TEST(w1_tv0030_breakable_damage_types_are_exact_classes) {
    Fixture* f = ready();
    if (!f) return;
    Object* hive = f->make("AliceGame.GameBreakableActor", nullptr, "HiveDamageTest");
    Object* listed = f->lk.find_class("Engine.DamageType");
    Object* derived = f->lk.find_class("Engine.DmgType_Fell");
    CHECK(hive && listed && derived && static_cast<Class*>(derived)->super_class() == listed);
    if (!hive || !listed || !derived) return;

    auto accepts = [&](Object* damage, bool expected) {
        bool accepted = !expected;
        bool called = call(*f->world, hive, "IsValidDamageType",
            Args{{[&](Property* param, uint8_t* out) {
                CHECK(param->pk == PropKind::Class);
                std::memcpy(out, &damage, sizeof damage);
            }}}, nullptr, 0,
            [&](Function* fn, const uint8_t* parms) {
                accepted = bool_get(fn->return_prop, parms + fn->return_prop->offset);
            });
        CHECK(called);
        CHECK_EQ(accepted, expected);
    };
    accepts(derived, true);
    accepts(nullptr, true);
    add_object(hive, "DamageTypes", listed);
    accepts(listed, true);
    accepts(derived, false);
    accepts(nullptr, false);
    add_object(hive, "DamageTypes", nullptr);
    accepts(nullptr, true);
}

namespace {
void put_struct_member(Object* o, const char* name, const char* member, const void* value, size_t size) {
    Property* p = prop(o, name);
    Property* m = p ? prop_struct_type(p)->find_prop(names().make(member)) : nullptr;
    if (m) std::memcpy(o->props + p->offset + m->offset, value, size);
}
}  // namespace

TEST(w1_tv0044_cooked_los_uses_view_and_pawn_range_and_rearms_after_stop) {
    if (skip_if_no_data()) return;
    Fixture fixture;
    CHECK(fixture.load());
    if (!fixture.ok) return;
    auto* f = &fixture;
    auto& w = *f->world;
    auto* trigger = f->make("Engine.Trigger_LOS", nullptr, "LookTrigger");
    auto* sequence = f->make("Engine.Sequence", nullptr, "LookSequence");
    auto* event = f->make("Engine.SeqEvent_LOS", sequence, "LookEvent");
    auto* player = f->make("Engine.PlayerController", nullptr, "LookController");
    auto* pawn = f->make("Engine.Pawn", nullptr, "LookPawn");
    auto* camera = f->make("Engine.Camera", nullptr, "LookCamera");
    CHECK(trigger && event && sequence && player && pawn && camera);
    if (!trigger || !event || !sequence || !player || !pawn || !camera) return;
    register_kismet_natives(*f->vm, w, false);
    put_bool(player, "bStatic", true);
    put_bool(pawn, "bStatic", true);
    w.prepare_begin_play();
    w.adopt_streamed_level(nullptr, {player, pawn, trigger});
    put(player, "Pawn", pawn);
    put(player, "PlayerCamera", camera);
    put(pawn, "Controller", player);
    put(trigger, "Location", Vec3{});

    put(event, "Originator", trigger);
    put_bool(sequence, "bEnabled", true);
    put_bool(event, "bEnabled", true);
    put_bool(event, "bPlayerOnly", false);
    put_bool(event, "bCheckForObstructions", false);
    put(event, "ScreenCenterDistance", 1000.f);
    put(event, "TriggerDistance", 4000.f);
    put(event, "ReTriggerDelay", 0.f);
    put(event, "MaxTriggerCount", int32_t(0));
    output(event, 0, "Look");
    output(event, 1, "Stop Look");
    add_object(sequence, "SequenceObjects", event);
    CHECK(w.kismet()->adopt_sequence(sequence, nullptr));
    CHECK(w.begun_play());
    CHECK(w.kismet()->check_activate(event, trigger, pawn, nullptr, true));
    auto* cache = prop(camera, "CameraCache");
    auto* pov = cache ? member(prop_struct_type(cache), "POV") : nullptr;
    auto* loc = pov ? member(prop_struct_type(pov), "Location") : nullptr;
    auto* rot = pov ? member(prop_struct_type(pov), "Rotation") : nullptr;
    auto* pc_list = prop(trigger, "PCsWithLOS");
    CHECK(cache && pov && loc && rot && pc_list);
    if (!cache || !pov || !loc || !rot || !pc_list) return;
    auto* view = camera->props + cache->offset + pov->offset;
    const auto set_view = [&](Vec3 pos) {
        std::memcpy(view + loc->offset, &pos, sizeof pos);
        const Rot3 east{};
        std::memcpy(view + rot->offset, &east, sizeof east);
    };
    const auto count = [&]() { return get<int32_t>(event, "TriggerCount"); };
    const auto listed = [&]() {
        return reinterpret_cast<const ScriptArray*>(trigger->props + pc_list->offset)->num;
    };
    const auto tick = [&]() {
        CHECK(w.event_parms(trigger, "Tick", [&](Function* fn, uint8_t* parms) {
            if (auto* dt = fn->find_prop(names().make("DeltaTime"))) arg_float(1.f / 30.f)(dt, parms + dt->offset);
        }));
    };
    put(pawn, "Location", Vec3{-4001, 0, 0});
    set_view({-1000, 0, 0});
    tick();
    CHECK_EQ(count(), 0);
    put(pawn, "Location", Vec3{-4000, 0, 0});
    set_view({0, -1000, 0});
    tick();
    CHECK_EQ(listed(), 0);
    set_view({-2000, -1000, 0});
    CHECK(w.event_parms(player, "GetPlayerViewPoint", {}, [&](Function* fn, const uint8_t* result) {
        Vec3 found{};
        if (auto* field = fn->find_prop(names().make("out_Location")))
            std::memcpy(&found, result + field->offset, sizeof found);
        CHECK_EQ(found.x, -2000.f);
        CHECK_EQ(found.y, -1000.f);
    }));
    tick();
    CHECK_EQ(listed(), 1);
    CHECK_EQ(count(), 1);
    tick();
    CHECK_EQ(count(), 1);
    put<Object*>(player, "Pawn", nullptr);
    set_view({3000, 0, 0});
    tick();
    CHECK_EQ(listed(), 1);
    put(player, "Pawn", pawn);
    tick();
    CHECK_EQ(listed(), 0);
    CHECK_EQ(count(), 2);
    set_view({-2000, -1000, 0});
    tick();
    CHECK_EQ(listed(), 1);
    CHECK_EQ(count(), 3);
    w.kismet()->remove_level({event, sequence, trigger});
    w.remove_level({player, pawn, trigger});
}

TEST(w1_tv0044_destroy_component_keeps_row_identity_and_owner_alive) {
    Fixture* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameKynapsePawn", nullptr, "TeardownPawn");
    auto* drop = f->make("AliceGame.AliceGameDropActor", nullptr, "TeardownDrop");
    auto* cylinder = f->make("Engine.CylinderComponent", pawn, "TeardownCylinder");
    auto* lamp = f->make("Engine.DynamicLightEnvironmentComponent", pawn, "TeardownLight");
    auto* inventory = f->make("Engine.InventoryManager", pawn, "TeardownInventory");
    auto* weapon = f->make("AliceGame.NPCWeapon_General_Melee_Blunt1", pawn, "TeardownWeapon");
    CHECK(pawn && drop && cylinder && lamp && inventory && weapon);
    if (!pawn || !drop || !cylinder || !lamp || !inventory || !weapon) return;
    std::array<Object*, 5> meshes{};
    constexpr auto rows = "NPCAttachmentComponentsArray";
    struct Field {
        Struct* type = nullptr;
        uint8_t* data = nullptr;
        void put_object(const char* name, Object* value) const {
            std::memcpy(data + member(type, name)->offset, &value, sizeof value);
        }
        Object* object(const char* name) const {
            Object* value = nullptr;
            std::memcpy(&value, data + member(type, name)->offset, sizeof value);
            return value;
        }
        void put_int(const char* name, int32_t value) const {
            std::memcpy(data + member(type, name)->offset, &value, sizeof value);
        }
        void put_byte(const char* name, uint8_t value) const { data[member(type, name)->offset] = value; }
        void put_flag(const char* name, bool value) const {
            auto* p = member(type, name);
            bool_set(p, data + p->offset, value);
        }
        bool flag(const char* name) const {
            auto* p = member(type, name);
            return bool_get(p, data + p->offset);
        }
    };
    auto field = [&](Object* owner, const char* name, int i) {
        Field row;
        row.data = link(owner, name, i, &row.type);
        return row;
    };
    auto slot = [&](int i) { return field(pawn, rows, i); };
    auto& components = *reinterpret_cast<ScriptArray*>(pawn->props + prop(pawn, "Components")->offset);
    array_free(components);
    add_object(pawn, "Components", cylinder);
    for (int i = 0; i < int(meshes.size()); ++i) {
        auto* mesh = meshes[i] = f->make("Engine.SkeletalMeshComponent", pawn,
                                        ("TeardownMesh" + std::to_string(i)).c_str());
        CHECK(mesh);
        if (!mesh) return;
        add_object(pawn, "Components", mesh);
        put(mesh, "Owner", pawn);
        put_bool(mesh, "bAttached", true);
        slot(i).put_object("CurrentAttachmentMeshComponent", mesh);
        slot(i).put_byte("NPCAttachmentComponentAttachType", 0);
    }
    const auto arr = [](Object* owner, const char* name) {
        return *reinterpret_cast<const ScriptArray*>(owner->props + prop(owner, name)->offset);
    };
    put_bool(pawn, "bCollideActors", true);
    put(pawn, "Mesh", meshes[0]);
    put(pawn, "InvManager", inventory);
    put(inventory, "InventoryChain", weapon);
    put(weapon, "Mesh", meshes[1]);
    field(pawn, "WeaponParas", 0).put_int("ComponentIndex", 1);
    field(pawn, "WeaponParas", 0).put_object("WeaponClass", weapon->cls);
    for (int i = 0; i < 2; ++i) {
        const auto shield = field(pawn, "ShieldComponentsArray", i);
        shield.put_int("ComponentIndex", i + 1);
        shield.put_flag("bAvaliable", true);
        shield.put_flag("bInShield", true);
    }
    slot(1).put_object("CurrentDropActor", drop);
    put(meshes[1], "ParentAnimComponent", meshes[0]);
    put(meshes[1], "LightEnvironment", lamp);
    auto& map = *reinterpret_cast<ScriptArray*>(meshes[1]->props + prop(meshes[1], "ParentBoneMap")->offset);
    array_resize(map, 1, sizeof(int32_t));

    for (int32_t invalid : {-1, 5}) npc_destroy_attachment_component(w, pawn, invalid);
    CHECK_EQ(arr(pawn, "Components").num, 6);
    CHECK(slot(1).object("CurrentDropActor") == drop);
    npc_destroy_attachment_component(w, pawn, 1);
    CHECK_EQ(arr(pawn, rows).num, 5);
    CHECK_EQ(arr(pawn, "Components").num, 5);
    CHECK(!slot(1).object("CurrentDropActor"));
    CHECK(!slot(1).object("CurrentAttachmentMeshComponent"));
    CHECK(!get<Object*>(meshes[1], "ParentAnimComponent"));
    CHECK_EQ(map.num, 0);
    CHECK(!get<Object*>(meshes[1], "LightEnvironment"));
    CHECK(get<Object*>(meshes[1], "PreviousLightEnvironment") == lamp);
    CHECK(!get_bool(meshes[1], "bAttached"));
    CHECK(!get<Object*>(meshes[1], "Owner"));
    CHECK(!get<Object*>(weapon, "Mesh"));
    CHECK(get<Object*>(inventory, "InventoryChain") == weapon);
    CHECK(!field(pawn, "ShieldComponentsArray", 0).flag("bAvaliable"));
    CHECK(!field(pawn, "ShieldComponentsArray", 0).flag("bInShield"));
    CHECK(field(pawn, "ShieldComponentsArray", 1).flag("bInShield"));
    CHECK(w.is_live(drop) && w.is_live(pawn));

    // The duplicate call and a meshless row must not clear a retained drop.
    npc_destroy_attachment_component(w, pawn, 1);
    slot(1).put_object("CurrentDropActor", drop);
    npc_destroy_attachment_component(w, pawn, 1);
    CHECK(slot(1).object("CurrentDropActor") == drop);
    CHECK_EQ(arr(pawn, "Components").num, 5);

    auto* sibling = f->make("Engine.SkeletalMeshComponent", pawn, "TeardownSibling");
    auto* child = f->make("Engine.SkeletalMeshComponent", pawn, "TeardownChild");
    CHECK(sibling && child);
    if (!sibling || !child) return;
    put(child, "Owner", pawn);
    put_bool(child, "bAttached", true);
    field(meshes[0], "Attachments", 0).put_object("Component", sibling);
    field(meshes[0], "Attachments", 1).put_object("Component", meshes[2]);
    field(meshes[2], "Attachments", 0).put_object("Component", child);
    w.set_skeletal_attachment(meshes[2], meshes[0], names().make("TestSocket"));
    slot(2).put_byte("NPCAttachmentComponentAttachType", 1);
    slot(2).put_int("AttachSocketComponentIndex", 0);
    npc_destroy_attachment_component(w, pawn, 2);
    CHECK_EQ(arr(meshes[0], "Attachments").num, 1);
    CHECK(field(meshes[0], "Attachments", 0).object("Component") == sibling);
    CHECK_EQ(arr(meshes[2], "Attachments").num, 1);
    CHECK(!w.skeletal_attachment(meshes[2]).parent);
    CHECK(!get<Object*>(child, "Owner"));
    CHECK(!get_bool(child, "bAttached"));
    CHECK_EQ(arr(pawn, "Components").num, 4);

    slot(3).put_byte("NPCAttachmentComponentAttachType", 1);
    slot(3).put_int("AttachSocketComponentIndex", -1);
    npc_destroy_attachment_component(w, pawn, 3);
    npc_destroy_attachment_component(w, pawn, 4);
    CHECK_EQ(arr(pawn, "Components").num, 2);
    CHECK_EQ(arr(pawn, rows).num, 5);
    auto* unregistered = f->make("Engine.SkeletalMeshComponent", pawn, "UnregisteredMesh");
    CHECK(unregistered);
    if (!unregistered) return;
    put(unregistered, "Owner", pawn);
    slot(0).put_object("CurrentAttachmentMeshComponent", unregistered);
    npc_destroy_attachment_component(w, pawn, 0);
    CHECK_EQ(arr(pawn, "Components").num, 2);
    CHECK(get<Object*>(unregistered, "Owner") == pawn);
    CHECK(get<Object*>(pawn, "Mesh") == meshes[0]);
    slot(0).put_object("CurrentAttachmentMeshComponent", meshes[0]);
    npc_destroy_attachment_component(w, pawn, 0);
    CHECK(!get<Object*>(pawn, "Mesh"));
    CHECK_EQ(arr(pawn, "Components").num, 1);
    CHECK(get_bool(pawn, "bCollideActors"));
    CHECK(w.is_live(pawn));
}

TEST(w1_tv0035_breakable_target_location_uses_live_render_origin) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* hive = f->make("AliceGame.GameBreakableActor", nullptr, "HiveAimTarget");
    auto* sphere = f->make("Engine.DrawSphereComponent", hive, "HiveAimSphere");
    auto* weapon = f->make("AliceGame.EyeStaff", nullptr, "HiveAimWeapon");
    CHECK(hive && sphere && weapon && prop(hive, "RenderComponent"));
    if (!hive || !sphere || !weapon || !prop(hive, "RenderComponent")) return;

    const auto query = [&](Object* requested_by, bool alternate, Vec3 expected) {
        Vec3 point{};
        CHECK(world.event_parms(hive, "GetTargetLocation", [&](Function* fn, uint8_t* parms) {
            for (auto* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                if (p->pk == PropKind::Object) arg_object(requested_by)(p, parms + p->offset);
                if (p->pk == PropKind::Bool) arg_bool(alternate)(p, parms + p->offset);
            }
        }, [&](Function* fn, const uint8_t* parms) {
            std::memcpy(&point, parms + fn->return_prop->offset, sizeof point);
        }));
        CHECK_EQ(point.x, expected.x);
        CHECK_EQ(point.y, expected.y);
        CHECK_EQ(point.z, expected.z);
    };
    const Vec3 actor_location{-152627.59375f, -101765.2265625f, -131295.546875f};
    const Vec3 render_origin{-152625.f, -101760.f, -131280.f};
    world.set_vec(hive, "Location", actor_location);
    world.set_vec(hive, "DrawScale3D", {1, 1, 1});
    world.set_float(hive, "DrawScale", 1.f);
    world.set_vec(sphere, "Translation", {render_origin.x - actor_location.x, render_origin.y - actor_location.y,
                                         render_origin.z - actor_location.z});
    put(hive, "RenderComponent", sphere);
    query(weapon, false, render_origin);
    world.set_vec(sphere, "Translation", {1, 2, 3});
    world.set_vec(hive, "Location", {1, 2, 3});
    query(nullptr, true, {2, 4, 6});
    put<Object*>(hive, "RenderComponent", nullptr);
    query(nullptr, true, {1, 2, 3});
}

TEST(w1_tv0035_intro_hive_keeps_zero_threshold_and_carries_overflow) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) {
        amrtest::skip("VoT_06 level package directory is not configured");
        return;
    }
    std::string error;
    auto level = Package::load_file(std::string(dir) + "/Chapter1_W1_VoT_06_NPC.upk", &error);
    CHECK(level);
    if (!level) return;
    Package* cooked = level.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(level)));
    if (!fixture.ok) return;
    auto& world = *fixture.world;
    register_audio_natives(*fixture.vm, world);
    auto* hive = fixture.lk.resolve(cooked, 611);
    auto* pepper = fixture.lk.find_class("AliceGame.DmgType_EyeStaff_RangeProjectile");
    auto* other = fixture.lk.find_class("AliceGame.DmgType_General_Melee_Blunt1");
    CHECK(hive && pepper && other);
    if (!hive || !pepper || !other) return;
    world.set_object(hive, "WorldInfo", world.world_info());
    world.set_bool(hive, "bHidden", false);
    world.set_bool(hive, "bCollideActors", true);
    const auto damage = [&](int32_t amount, Class* damage_type) {
        return world.event_parms(hive, "TakeDamage", [&](Function* fn, uint8_t* parms) {
            if (const auto* p = fn->find_prop(names().make("Damage")))
                std::memcpy(parms + p->offset, &amount, sizeof amount);
            if (const auto* p = fn->find_prop(names().make("DamageType")))
                std::memcpy(parms + p->offset, &damage_type, sizeof damage_type);
        });
    };
    const auto* steps = prop(hive, "BreakableSteps");
    const auto* inner = prop_inner(steps);
    const auto* layout = prop_struct_type(inner);
    const auto* threshold = layout ? layout->find_prop(names().make("DamageThreshold")) : nullptr;
    CHECK(threshold && get<ScriptArray>(hive, "BreakableSteps").num == 2);
    if (!threshold || get<ScriptArray>(hive, "BreakableSteps").num != 2) return;
    const auto remaining = [&](int32_t index) {
        const auto rows = get<ScriptArray>(hive, "BreakableSteps");
        const auto* row = static_cast<const uint8_t*>(rows.data) + size_t(index) * prop_element_stride(inner);
        float result;
        std::memcpy(&result, row + threshold->offset, sizeof result);
        return result;
    };
    CHECK(damage(200, other));
    CHECK_EQ(remaining(0), 10.f);
    CHECK_EQ(remaining(1), 10.f);
    for (int32_t shot = 1; shot <= 10; ++shot) {
        const bool delivered = damage(2, pepper);
        if (!delivered) {
            for (const auto& error : world.event_errors())
                std::printf("    shot %d: %s\n", shot, error.first.c_str());
        }
        CHECK(delivered);
        CHECK_EQ(get<int32_t>(hive, "CurrentBreakableStep"), shot <= 5 ? 0 : 1);
        CHECK_EQ(remaining(0), 10.f - float(std::min(shot, 6)) * 2.f);
        CHECK_EQ(remaining(1), shot <= 5 ? 10.f : 20.f - float(shot) * 2.f);
        CHECK(world.get_bool(hive, "bCollideActors"));
    }
}

TEST(w1_tv0022_breakable_copies_initialized_lighting_to_emitter) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* breakable = f->make("AliceGame.GameBreakableActor", nullptr, "BreakLightingSource");
    auto* emitter = f->make("Engine.EmitterSpawnable", nullptr, "BreakLightingEmitter");
    auto* component = f->make("Engine.ParticleSystemComponent", emitter, "BreakLightingComponent");
    const auto* src = prop(breakable, "ParticleLightingChannels");
    const auto* dst = prop(component, "LightingChannels");
    const auto* channels = prop_struct_type(src);
    CHECK(breakable && emitter && component && channels && prop_struct_type(dst) == channels);
    if (!breakable || !emitter || !component || !channels || prop_struct_type(dst) != channels) return;
    const auto* initialized = channels->find_prop(names().make("bInitialized"));
    const auto* static_channel = channels->find_prop(names().make("Static"));
    const auto* dynamic_channel = channels->find_prop(names().make("Dynamic"));
    CHECK(initialized && static_channel && dynamic_channel);
    if (!initialized || !static_channel || !dynamic_channel) return;
    auto* source_mask = breakable->props + src->offset;
    auto* emitter_mask = component->props + dst->offset;
    put(emitter, "ParticleSystemComponent", component);
    bool_set(initialized, source_mask + initialized->offset, false);
    bool_set(static_channel, source_mask + static_channel->offset, true);
    bool_set(dynamic_channel, source_mask + dynamic_channel->offset, false);
    bool_set(static_channel, emitter_mask + static_channel->offset, false);
    bool_set(dynamic_channel, emitter_mask + dynamic_channel->offset, true);
    world.set_bool(breakable, "bParticlesAcceptLights", true);
    world.set_bool(breakable, "bParticlesAcceptDynamicLights", false);
    world.set_bool(component, "bAcceptsLights", false);
    world.set_bool(component, "bAcceptsDynamicLights", true);

    CHECK(call(world, breakable, "SetParticlesLighting", Args{{arg_object(emitter)}}));
    CHECK(world.get_bool(component, "bAcceptsLights"));
    CHECK(!world.get_bool(component, "bAcceptsDynamicLights"));
    CHECK(bool_get(initialized, source_mask + initialized->offset));
    CHECK(bool_get(initialized, emitter_mask + initialized->offset));
    CHECK(bool_get(static_channel, emitter_mask + static_channel->offset));
    CHECK(!bool_get(dynamic_channel, emitter_mask + dynamic_channel->offset));
}

TEST(w1_tv0030_kynapse_physics_asset_collision_edits_only_two_flags) {
    Fixture* f = ready();
    if (!f) return;
    Object* pawn = f->make("AliceGame.AliceGameKynapsePawn", nullptr, "PawnCollisionTest");
    Object* cylinder = f->make("Engine.CylinderComponent", pawn, "Cylinder");
    Object* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "Mesh");
    CHECK(pawn && cylinder && mesh);
    if (!pawn || !cylinder || !mesh) return;
    put(pawn, "CylinderComponent", cylinder);
    put(pawn, "Mesh", mesh);
    put(pawn, "Physics", uint8_t{4});
    put_bool(cylinder, "BlockActors", true);
    put_bool(cylinder, "CollideActors", true);
    put_bool(mesh, "BlockNonZeroExtent", false);
    put_bool(mesh, "BlockZeroExtent", false);
    CHECK(call(*f->world, pawn, "EnableKynapsePawnPhysicalAssetCollision", {}));
    CHECK(!get_bool(cylinder, "BlockActors"));
    CHECK(get_bool(cylinder, "CollideActors"));
    CHECK(get_bool(mesh, "BlockNonZeroExtent"));
    CHECK(!get_bool(mesh, "BlockZeroExtent"));
    CHECK_EQ(get<uint8_t>(pawn, "Physics"), 4);

    put(pawn, "Mesh", static_cast<Object*>(nullptr));
    put_bool(cylinder, "BlockActors", true);
    CHECK(call(*f->world, pawn, "EnableKynapsePawnPhysicalAssetCollision", {}));
    CHECK(!get_bool(cylinder, "BlockActors"));

    put(pawn, "CylinderComponent", static_cast<Object*>(nullptr));
    put(pawn, "Mesh", mesh);
    put_bool(mesh, "BlockNonZeroExtent", false);
    CHECK(call(*f->world, pawn, "EnableKynapsePawnPhysicalAssetCollision", {}));
    CHECK(get_bool(mesh, "BlockNonZeroExtent"));
}

TEST(w1_tv0033_get_weapon_mesh_preserves_component_identity_and_nulls) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* weapon = f->make("AliceGame.EyeStaff", nullptr, "PepperMeshWeapon");
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "PepperMeshPawn");
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "PepperMeshController");
    CHECK(weapon && pawn && controller);
    if (!weapon || !pawn || !controller) return;
    Object* model = nullptr;
    for (const auto& package : f->lk.packages())
        if (package->name() == "AliceGame") model = f->lk.resolve(package.get(), 41729);
    CHECK(model && model->cls && model->props);
    if (!model || !model->cls || !model->props) return;
    auto* mesh = world.new_subobject(model->cls, weapon, model);
    auto* pawn_mesh = f->make("Engine.SkeletalMeshComponent", pawn, "PepperFixturePawnMesh");
    CHECK(mesh && pawn_mesh && mesh != pawn_mesh);
    if (!mesh || !pawn_mesh) return;
    put(weapon, "Mesh", mesh);
    put(pawn, "Mesh", pawn_mesh);
    CHECK(mesh->archetype == model);
    auto* skeletal_asset = world.get_object(mesh, "SkeletalMesh");
    CHECK(skeletal_asset && names().str(skeletal_asset->name) == "SK_PepperGrinderA");

    const auto resolve = [&] {
        Object* result = nullptr;
        CHECK(call(world, weapon, "GetWeaponMesh", {}, reinterpret_cast<uint8_t*>(&result),
                   sizeof result));
        return result;
    };
    world.set_object(weapon, "Instigator", pawn);
    world.set_object(pawn, "Controller", controller);
    world.set_byte(weapon, "WeaponPositionType", 0);
    CHECK(resolve() == mesh);
    auto* state = f->lk.find("AliceGame.AlicePlayerController.FirstPersonView");
    CHECK(state && state->kind == ObjKind::State);
    if (state && state->kind == ObjKind::State)
        f->vm->state_of(controller).state = static_cast<State*>(state);
    CHECK(resolve() == mesh);
    CHECK_EQ(world.get_byte(weapon, "WeaponPositionType"), 0u);

    world.set_byte(weapon, "WeaponPositionType", 2);
    CHECK(resolve() == pawn_mesh);
    put(pawn, "Mesh", static_cast<Object*>(nullptr));
    CHECK(!resolve());
    world.set_object(weapon, "Instigator", nullptr);
    CHECK(!resolve());
    world.set_byte(weapon, "WeaponPositionType", 1);
    CHECK(resolve() == mesh);
    world.set_byte(weapon, "WeaponPositionType", 99);
    CHECK(resolve() == mesh);

    world.set_byte(weapon, "WeaponPositionType", 0);
    put(weapon, "Mesh", static_cast<Object*>(nullptr));
    put(pawn, "Mesh", pawn_mesh);
    world.set_object(weapon, "Instigator", pawn);
    CHECK(!resolve());
}

TEST(w1_tv0033_muzzle_socket_uses_the_cooked_wp3_attachment) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* alice_model = alice_export(*f, 17780);
    auto* weapon_model = alice_export(*f, 20060);
    CHECK(alice_model && weapon_model);
    if (!alice_model || !weapon_model) return;
    auto* alice = world.spawn(alice_model->cls, nullptr, {}, {40000, 40000, 40000}, {},
                             alice_model, nullptr);
    auto* weapon = world.spawn(weapon_model->cls, nullptr, {}, {0, 0, 0}, {},
                              weapon_model, nullptr, alice);
    CHECK(alice && weapon);
    if (!alice || !weapon) return;
    auto* parent = get<Object*>(alice, "Mesh");
    auto* mesh = get<Object*>(weapon, "Mesh");
    CHECK(parent && mesh);
    if (!parent || !mesh) return;
    animtree_preload(f->lk);
    world.set_float(mesh, "Scale", 1.f);
    world.set_vec(mesh, "Scale3D", {1.f, 1.f, 1.f});
    world.set_vec(mesh, "Translation", {});
    world.set_rot(mesh, "Rotation", {});
    const Name wp3 = names().make("Wp3");
    CHECK(call(world, parent, "AttachComponentToSocket",
               {{arg_object(mesh), [wp3](Property*, uint8_t* out) { put_name(out, wp3); }}}));
    BoneXform anchor;
    float scale = 1.f;
    CHECK(animtree_runtime(world, parent)->socket_transform(wp3, 0, &anchor.pos, nullptr,
                                                            &anchor.rot, &scale));
    const auto muzzle = names().make("Muzzle_Light");
    Vec3 local{}, actual{};
    auto* runtime = animtree_runtime(world, mesh);
    CHECK(runtime && runtime->socket_transform(muzzle, 1, &local, nullptr));
    CHECK(runtime && runtime->socket_transform(muzzle, 0, &actual, nullptr));
    const Vec3 expected = xform_point(anchor, {local.x * scale, local.y * scale, local.z * scale});
    CHECK_NEAR(actual.x, expected.x, .01);
    CHECK_NEAR(actual.y, expected.y, .01);
    CHECK_NEAR(actual.z, expected.z, .01);

    // The render observer uses the attached weapon's live component and
    // visual body basis, not the weapon actor's unrelated spawn Location.
    vita::CombatVisuals visuals;
    vita::CombatFrame visual_frame;
    vita::NpcEntry entry;
    entry.kind = vita::NpcEntry::Kind::Weapon;
    auto* asset = world.get_object(mesh, "SkeletalMesh");
    CHECK(asset != nullptr);
    if (asset) {
        entry.mesh_path = asset->path();
        vita::AliceMesh cooked;
        cooked.vertices.resize(1);
        visuals.add(entry, 0, cooked);
        put(alice, "Weapon", weapon);
        world.set_bool(alice, "bHidden", false);
        world.set_bool(weapon, "bHidden", false);
        world.set_bool(weapon, "bFadeToHide", false);
        const auto* tree = world.find_animtree_runtime(parent);
        CHECK(tree);
        BoneXform hand;
        Vec3 socket_scale;
        CHECK(tree && tree->render_socket_transform(wp3, &hand, &socket_scale, true));
        visuals.capture(world, alice, nullptr, visual_frame);
        const auto& row = visual_frame.slots[vita::kCombatWeaponSlot];
        CHECK(row.actor == weapon && row.socket == wp3);
        const Vec3 hand_world = mat4_point(vita::combat_alice_body_matrix(world, alice), hand.pos);
        CHECK_NEAR(row.world.m[12], hand_world.x, .01);
        CHECK_NEAR(row.world.m[13], hand_world.y, .01);
        CHECK_NEAR(row.world.m[14], hand_world.z, .01);
        world.set_bool(mesh, "HiddenGame", true);
        visuals.capture(world, alice, nullptr, visual_frame);
        CHECK(!row.actor);
        world.set_bool(mesh, "HiddenGame", false);
        world.set_bool(weapon, "bFadeToHide", true);
        visuals.capture(world, alice, nullptr, visual_frame);
        CHECK(!row.actor);
        world.set_bool(weapon, "bFadeToHide", false);
        world.detach_skeletal_attachment(parent, mesh);
        visuals.capture(world, alice, nullptr, visual_frame);
        CHECK(!row.actor);
    }
    world.destroy(weapon);
    world.destroy(alice);
}

TEST(combat_visual_pawn_slots_rebind_on_visibility_destruction_and_unload) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* model = alice_export(*f, 17780);
    CHECK(model);
    if (!model) return;
    auto spawn = [&](float offset) {
        Object* pawn = world.spawn(model->cls, nullptr, {}, {40000 + offset, 40000, 40000},
                                   {}, model, nullptr);
        world.set_bool(pawn, "bHidden", false);
        return pawn;
    };
    auto* first = spawn(0);
    auto* second = spawn(10);
    CHECK(first && second);
    if (!first || !second) return;
    auto* component = vita::combat_mesh_component(world, first);
    auto* asset = world.get_object(component, "SkeletalMesh");
    CHECK(asset && component);
    if (asset) {
        vita::NpcEntry entry;
        entry.kind = vita::NpcEntry::Kind::Mesh;
        entry.mesh_path = asset->path();
        vita::AliceMesh mesh;
        mesh.vertices.resize(1);
        vita::CombatVisuals visuals;
        vita::CombatFrame frame;
        visuals.add(entry, 3, mesh);
        visuals.capture(world, nullptr, nullptr, frame);
        CHECK_EQ(frame.bound_pawns, size_t(2));
        CHECK(frame.slots[0].actor == first && frame.slots[1].actor == second);
        CHECK(frame.slots[0].mesh == 3 && frame.slots[0].pose.empty());
        world.set_bool(first, "bHidden", true);
        visuals.capture(world, nullptr, nullptr, frame);
        CHECK(frame.slots[0].actor == second && !frame.slots[1].actor);
        world.set_bool(first, "bHidden", false);
        world.destroy(second);
        visuals.capture(world, nullptr, nullptr, frame);
        CHECK(frame.slots[0].actor == first && !frame.slots[1].actor);
        world.remove_level({first});
        visuals.capture(world, nullptr, nullptr, frame);
        CHECK(!frame.slots[0].actor && frame.bound_pawns == 0);
    }
    world.destroy(first);
    world.destroy(second);
}

namespace {

struct MuzzleFallbackTrace {
    NativeFn get_weapon_mesh = nullptr;
    int getter_calls = 0;
    std::vector<Name> socket_queries;
};
MuzzleFallbackTrace muzzle_fallback_trace;

void trace_weapon_mesh(Vm& vm, Frame& frame, Object* self, uint8_t* result) {
    ++muzzle_fallback_trace.getter_calls;
    muzzle_fallback_trace.get_weapon_mesh(vm, frame, self, result);
}

void trace_fallback_socket(Vm& vm, Frame& frame, Object*, uint8_t* result) {
    const auto socket = vm.get_name(frame);
    uint8_t location_scratch[sizeof(Vec3)]{};
    uint8_t rotation_scratch[sizeof(Rot3)]{};
    auto* location = vm.get_ref(frame, location_scratch);
    vm.get_ref(frame, rotation_scratch);
    vm.get_int(frame);
    vm.finish(frame);
    muzzle_fallback_trace.socket_queries.push_back(socket);
    const bool found = socket == names().make("MuzzleFX_Gen");
    if (location && found) put_vec(location, {15.f, 25.f, 35.f});
    if (result) amr::put_bool(result, found);
}

struct HeardNoise {
    float loudness;
    Object* maker;
    Name type;
};
std::vector<HeardNoise> heard_noises;

void capture_heard_noise(Vm& vm, Frame& frame, Object*, uint8_t*) {
    const auto loudness = vm.get_float(frame);
    auto* maker = vm.get_object(frame);
    const auto type = vm.get_name(frame);
    vm.finish(frame);
    heard_noises.push_back({loudness, maker, type});
}

}  // namespace

TEST(w1_tv0033_missing_muzzle_light_socket_queries_the_ordinary_muzzle) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    auto& world = *f.world;
    auto& vm = *f.vm;
    auto* weapon = f.make("AliceGame.EyeStaff", nullptr, "PepperFallbackWeapon");
    auto* model = alice_export(f, 41729);
    CHECK(weapon && model && model->cls && model->props);
    if (!weapon || !model || !model->cls || !model->props) return;
    auto* mesh = world.new_subobject(model->cls, weapon, model);
    CHECK(mesh);
    if (!mesh) return;
    put(weapon, "Mesh", mesh);
    world.set_byte(weapon, "WeaponPositionType", 0);
    world.set_name(weapon, "MuzzleLightSocket", names().make("Muzzle_Light"));
    world.set_name(weapon, "WeaponMuzzleSocket", names().make("MuzzleFX_Gen"));

    auto* getter = vm.find_function(weapon, names().make("GetWeaponMesh"));
    CHECK(getter && vm.native_of(getter));
    if (!getter || !vm.native_of(getter)) return;
    muzzle_fallback_trace = {};
    muzzle_fallback_trace.get_weapon_mesh = vm.native_of(getter);
    CHECK(vm.register_native(getter->path(), trace_weapon_mesh));
    CHECK(vm.register_native("Engine.SkeletalMeshComponent.GetSocketWorldLocationAndRotation",
                             trace_fallback_socket));
    Vec3 point{};
    CHECK(world.event_parms(weapon, "GetMuzzleLightLoc", {},
        [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) std::memcpy(&point, parms + fn->return_prop->offset, sizeof point);
        }));
    CHECK_EQ(muzzle_fallback_trace.getter_calls, 2);
    const std::vector<Name> expected{names().make("Muzzle_Light"), names().make("MuzzleFX_Gen")};
    CHECK(muzzle_fallback_trace.socket_queries == expected);
    CHECK_EQ(point.x, 15.f);
    CHECK_EQ(point.y, 25.f);
    CHECK_EQ(point.z, 35.f);
}

TEST(w1_tv0033_cooked_flash_precedes_authority_spawn_and_flight_effects) {
    Fixture* f = ready();
    if (!f) return;
    const auto ordered = [&](const char* path, std::initializer_list<const char*> expected) {
        auto* object = f->lk.find(path);
        CHECK(object && object->kind == ObjKind::Function);
        if (!object || object->kind != ObjKind::Function) return;
        auto next = expected.begin();
        auto visit = [&](Name name) {
            if (next != expected.end() && name == names().make(*next)) ++next;
        };
        ScriptVisitor visitor;
        visitor.on_virtual_call = [&](int32_t, Name name) { visit(name); };
        visitor.on_function_ref = [&](int32_t, uint32_t id) {
            if (auto* target = f->lk.object(id)) visit(target->name);
        };
        CHECK(walk_script(static_cast<Function*>(object)->script, visitor, nullptr));
        CHECK(next == expected.end());
    };
    ordered("Engine.Weapon.ProjectileFire", {"IncrementFlashCount", "Spawn", "Spawn",
                                             "InitFromWeaponLevelData", "Init"});
    ordered("Engine.Weapon.IncrementFlashCount", {"IncrementFlashCount"});
    ordered("Engine.Pawn.IncrementFlashCount", {"Internal_IncrementFlashCount"});
    ordered("Engine.Pawn.Internal_IncrementFlashCount", {"FlashCountUpdated"});
    ordered("Engine.Pawn.FlashCountUpdated", {"WeaponFired"});
    ordered("Engine.Pawn.WeaponFired", {"PlayFireEffects"});
    ordered("AliceGame.AliceGameWeapon.PlayFireEffects", {"CauseMuzzleFlash"});
    ordered("AliceGame.AliceGameWeapon.CauseMuzzleFlash", {"CauseMuzzleFlashLight"});
    ordered("AliceGame.EyeStaff.CauseMuzzleFlashLight", {"GetMuzzleLightLoc",
         "SpawnTemplateExplosionLight", "ResetLight"});
    ordered("AliceGame.EyeStaff.GetMuzzleLightLoc", {"GetWeaponMesh", "GetWeaponMesh",
         "GetSocketWorldLocationAndRotation"});
    ordered("AliceGame.AliceGameEmitterPool.SpawnTemplateExplosionLight",
            {"SetTemplate", "SetTranslation", "AttachComponent"});
    ordered("AliceGame.AliceGameWeapon.ProjectileFire",
            {"ProjectileFire", "ResetProjectileInitPara", "SpawnFlightEffects"});
}

TEST(w1_portal_projectile_transforms_distinguish_points_from_directions) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* from = f->make("Engine.PortalTeleporter", nullptr, "PepperSourcePortal");
    auto* to = f->make("Engine.PortalTeleporter", nullptr, "PepperDestinationPortal");
    auto* capture = f->make("Engine.SceneCapturePortalComponent", from, "PepperPortalCapture");
    CHECK(from && to && capture);
    if (!from || !to || !capture) return;
    put(from, "SceneCapture", capture);
    world.set_vec(from, "Location", {10.f, 20.f, 30.f});
    world.set_vec(from, "PrePivot", {1.f, 2.f, -3.f});
    world.set_rot(from, "Rotation", {0, 16384, 0});
    world.set_float(from, "DrawScale", 2.f);
    world.set_vec(from, "DrawScale3D", {1.f, 2.f, 3.f});
    world.set_vec(to, "Location", {100.f, 200.f, 300.f});
    world.set_vec(to, "PrePivot", {1.f, 1.f, 1.f});
    world.set_rot(to, "Rotation", {0, 32768, 0});
    world.set_float(to, "DrawScale", 1.f);
    world.set_vec(to, "DrawScale3D", {3.f, 2.f, 4.f});
    const auto transform = [&](const char* native, Vec3 input) {
        Vec3 output{};
        CHECK(call(world, from, native,
                   {{[&](Property*, uint8_t* out) { put_vec(out, input); }}},
                   reinterpret_cast<uint8_t*>(&output), sizeof output));
        return output;
    };
    const Vec3 point{-2.f, 24.f, 36.f};
    const Vec3 direction{2.f, 3.f, 4.f};
    CHECK_EQ(transform("TransformHitLocation", point).y, point.y);
    CHECK_EQ(transform("TransformVectorDir", direction).x, direction.x);

    world.set_object(from, "SisterPortal", to);
    const auto exit_point = transform("TransformHitLocation", point);
    CHECK_NEAR(exit_point.x, 112.f, .001f);
    CHECK_NEAR(exit_point.y, 192.f, .001f);
    CHECK_NEAR(exit_point.z, 288.f, .001f);
    const auto exit_direction = transform("TransformVectorDir", direction);
    CHECK_NEAR(exit_direction.x, -3.f, .001f);
    CHECK_NEAR(exit_direction.y, 2.f, .001f);
    CHECK_NEAR(exit_direction.z, 4.f, .001f);

    put(from, "SceneCapture", static_cast<Object*>(nullptr));
    CHECK_EQ(transform("TransformHitLocation", point).y, point.y);
    CHECK_EQ(transform("TransformVectorDir", direction).x, direction.x);
}

TEST(w1_weapon_noise_uses_live_hearing_and_suppresses_duplicate_reports) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    auto& world = *f.world;
    auto& vm = *f.vm;
    auto* weapon = f.make("Engine.Actor", nullptr, "PepperNoiseMaker");
    auto* player = f.make("Engine.Pawn", nullptr, "PepperNoiseInstigator");
    auto* player_controller = f.make("Engine.PlayerController", nullptr, "PepperNoiseController");
    auto* listener = f.make("Engine.Pawn", nullptr, "PepperNoiseListener");
    auto* controller_class = f.lk.find_class("AliceGame.AliceGameKynapseAIController");
    CHECK(weapon && player && player_controller && listener && controller_class);
    if (!weapon || !player || !player_controller || !listener || !controller_class) return;
    auto* controller = world.spawn(controller_class, nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(controller);
    if (!controller) return;
    auto* callback = vm.find_function(controller, names().make("HearNoise"));
    CHECK(callback);
    if (!callback) return;
    callback->func_flags |= FUNC_Native;
    callback->script.clear();
    CHECK(vm.register_native(callback->path(), capture_heard_noise));
    const auto probe = names().make("HearNoise");
    vm.state_of(controller);
    CHECK(vm.is_event_probed(controller, probe));

    world.set_object(weapon, "Owner", player);
    world.set_object(weapon, "Instigator", player);
    world.set_object(player, "Instigator", player);
    world.set_object(player, "Controller", player_controller);
    world.set_object(controller, "Pawn", listener);
    world.set_float(player, "SoundDampening", .5f);
    world.set_vec(listener, "Location", {140.f, 0.f, 0.f});
    world.set_float(listener, "HearingThreshold", 200.f);
    world.set_bool(listener, "bLOSHearing", false);
    const auto type = names().make("PepperFire");
    auto* make_noise = vm.find_function(weapon, names().make("MakeNoise"));
    CHECK(make_noise && vm.native_of(make_noise));
    if (!make_noise || !vm.native_of(make_noise)) return;
    const auto emit = [&](float loudness) {
        uint8_t arguments[1 + sizeof(float) + 1 + sizeof(Name) + 1]{};
        arguments[0] = EX_FloatConst;
        put_float(arguments + 1, loudness);
        arguments[1 + sizeof(float)] = EX_NameConst;
        put_name(arguments + 2 + sizeof(float), type);
        arguments[sizeof(arguments) - 1] = EX_EndFunctionParms;
        Frame frame;
        frame.node = make_noise;
        frame.object = weapon;
        frame.code = arguments;
        frame.code_size = sizeof arguments;
        vm.native_of(make_noise)(vm, frame, weapon, nullptr);
    };

    heard_noises.clear();
    emit(1.f);
    CHECK_EQ(heard_noises.size(), size_t(1));
    if (!heard_noises.empty()) {
        CHECK_EQ(heard_noises[0].loudness, .5f);
        CHECK(heard_noises[0].maker == weapon);
        CHECK(heard_noises[0].type == type);
    }
    emit(1.f);
    CHECK_EQ(heard_noises.size(), size_t(1));
    emit(2.f);
    CHECK_EQ(heard_noises.size(), size_t(2));

    CHECK(vm.set_lifecycle_probe(controller, probe, false));
    emit(4.f);
    CHECK_EQ(heard_noises.size(), size_t(2));
    CHECK(vm.set_lifecycle_probe(controller, probe, true));
    world.set_byte(world.world_info(), "NetMode", 3);
    emit(8.f);
    CHECK_EQ(heard_noises.size(), size_t(2));
    world.set_byte(world.world_info(), "NetMode", 0);
    world.set_vec(listener, "Location", {1000.f, 0.f, 0.f});
    emit(8.f);
    CHECK_EQ(heard_noises.size(), size_t(2));
    heard_noises.clear();
}

TEST(w1_tv0033_explosion_light_copies_template_and_resets_clock) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* light = f->make("AliceGame.AliceExplosionLight", nullptr, "PepperFlashLight");
    CHECK(light);
    if (!light) return;
    CHECK(call(world, light, "SetTemplate", Args{{[](Property* property, uint8_t* value) {
        auto* layout = prop_struct_type(property);
        const auto* clock = member(layout, "HighDetailFrameTime");
        const auto* check = member(layout, "bCheckFrameRate");
        const auto* shadows = member(layout, "CastShadows");
        const auto* rows = member(layout, "TimeShift");
        CHECK(clock && check && shadows && rows);
        if (!clock || !check || !shadows || !rows) return;
        const float frame_time = .035f;
        std::memcpy(value + clock->offset, &frame_time, sizeof frame_time);
        bool_set(check, value + check->offset, true);
        bool_set(shadows, value + shadows->offset, true);
        auto& shifts = *reinterpret_cast<ScriptArray*>(value + rows->offset);
        array_resize(shifts, 1, prop_element_stride(prop_inner(rows)));
    }}}));
    CHECK_EQ(world.get_float(light, "HighDetailFrameTime"), .035f);
    CHECK_EQ(get<ScriptArray>(light, "TimeShift").num, 1);
    for (const char* flag : {"bCheckFrameRate", "CastShadows", "CastStaticShadows",
                             "CastDynamicShadows", "bCastCompositeShadow"})
        CHECK(world.get_bool(light, flag));

    world.set_bool(light, "bEnabled", false);
    world.set_bool(light, "bNeedsReattach", false);
    world.set_float(light, "Lifetime", .808f);
    put(light, "TimeShiftIndex", int32_t(2));
    CHECK(call(world, light, "ResetLight", {}));
    CHECK(world.get_bool(light, "bEnabled"));
    CHECK(world.get_bool(light, "bNeedsReattach"));
    world.set_bool(light, "bNeedsReattach", false);
    CHECK(call(world, light, "ResetLight", {}));
    CHECK(!world.get_bool(light, "bNeedsReattach"));
    CHECK_EQ(world.get_float(light, "Lifetime"), 0.f);
    CHECK_EQ(get<int32_t>(light, "TimeShiftIndex"), 0);
    CHECK_EQ(get<ScriptArray>(light, "TimeShift").num, 1);
}

TEST(w1_tv0033_projectile_spawn_owns_tracker_trace_and_flight_component) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* player = f->make("AliceGame.AlicePawn", nullptr, "PepperShotOwner");
    auto* projectile_class = f->lk.find_class("AliceGame.PepperGrinderPrimaryProjectile");
    CHECK(player && projectile_class);
    if (!player || !projectile_class) return;
    std::string error;
    auto* shot = world.spawn(projectile_class, nullptr, {}, {}, {}, nullptr, &error, player);
    auto* other = world.spawn(projectile_class, nullptr, {}, {}, {}, nullptr, &error, player);
    CHECK(shot && other);
    if (!shot || !other) return;
    CHECK(world.get_object(shot, "Instigator") == player);
    for (const char* property : {"ProjTrace", "RangeAttackActorList", "ProjFlightEffects"}) {
        auto* child = get<Object*>(shot, property);
        auto* other_child = get<Object*>(other, property);
        CHECK(child && child->outer == shot);
        CHECK(other_child && other_child->outer == other);
        CHECK(child != other_child);
    }

    auto* psc = get<Object*>(shot, "ProjFlightEffects");
    auto* model = f->make("Engine.ParticleSystem", nullptr, "PepperFlightTemplate");
    CHECK(psc && model);
    if (!psc || !model) return;
    auto* distances = prop(model, "LODDistances");
    CHECK(distances && distances->pk == PropKind::Array);
    if (!distances || distances->pk != PropKind::Array) return;
    auto& lods = *reinterpret_cast<ScriptArray*>(model->props + distances->offset);
    array_resize(lods, 2, prop_element_stride(prop_inner(distances)));
    world.set_object(shot, "ProjFlightEffectTemplate", model);
    for (const char* property : {"AbsoluteTranslation", "AbsoluteRotation", "AbsoluteScale"})
        world.set_bool(psc, property, true);

    auto* info = world.world_info();
    const bool saved = world.get_bool(info, "bDropDetail");
    world.set_bool(info, "bDropDetail", true);
    CHECK(world.event(shot, "SpawnFlightEffects"));
    world.set_bool(info, "bDropDetail", saved);
    for (const char* property : {"AbsoluteTranslation", "AbsoluteRotation", "AbsoluteScale"})
        CHECK(!world.get_bool(psc, property));
    CHECK(world.get_bool(psc, "bUpdateComponentInTick"));
    CHECK_EQ(get<int32_t>(psc, "LODLevel"), 1);
    CHECK(world.get_object(psc, "Owner") == shot);
    world.destroy(shot);
    world.destroy(other);
}

TEST(w1_tv0031_primary_reset_prepares_the_untargeted_trace) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* player = f->make("AliceGame.AlicePawn", nullptr, "PepperResetInstigator");
    auto* weapon = f->make("AliceGame.EyeStaff", nullptr, "PepperResetWeapon");
    auto* shot = f->make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "PepperResetShot");
    auto* trace = f->make("AliceGame.PepperGrinderPrimaryProjectileTrace", shot, "PepperResetTrace");
    auto* tracker = f->make("AliceGame.AttackActorInfo", shot, "PepperResetTracker");
    CHECK(player && weapon && shot && trace && tracker);
    if (!player || !weapon || !shot || !trace || !tracker) return;
    world.set_object(weapon, "Instigator", player);
    put<Object*>(weapon, "Mesh", nullptr);
    world.set_object(shot, "RangeAttackActorList", tracker);
    world.set_object(shot, "ProjTrace", trace);
    const auto set_launch = [&] {
        world.set_vec(shot, "Location", {1.f, 2.f, 3.f});
        world.set_vec(shot, "Velocity", {3.f, 4.f, 0.f});
    };
    set_launch();
    world.set_float(shot, "Speed", 42.f);
    world.set_float(shot, "MaxShotDist", 10.f);
    world.set_float(shot, "CheckRadius", 30.f);
    world.set_float(shot, "DamageRadius", 20.f);
    world.set_float(shot, "RadiusDamageTime", .125f);
    put(shot, "KnockBackID", int32_t(-1));
    struct Args input{{[&](Property*, uint8_t* value) { put_object(value, shot); }}};
    CHECK(call(world, weapon, "ResetProjectileInitPara", input));
    CHECK_EQ(world.get_float(shot, "DamageRadius"), 50.f);
    CHECK_EQ(world.get_float(shot, "RadiusDamageLeftTime"), .125f);
    CHECK_EQ(world.get_float(trace, "RefSpeed"), 42.f);
    CHECK(!world.get_object(trace, "TargetEnemyActor"));
    auto dest = world.get_vec(trace, "DestLocation");
    CHECK_NEAR(dest.x, 7.f, 1e-4);
    CHECK_NEAR(dest.y, 10.f, 1e-4);
    CHECK_NEAR(dest.z, 3.f, 1e-4);
    CHECK(!world.get_name(trace, "ReplacedFireSocket").none());

    // TV-0034 light and rigid-ball reset lanes share the same base lifetime.
    Object* light = f->make("Engine.PointLightComponent", shot, "PepperResetLight");
    Object* ball = f->make("Engine.Actor", nullptr, "PepperResetBall");
    CHECK(light && ball);
    if (!light || !ball) return;
    put(shot, "ProjectileLight", light);
    const float prior_life = world.get_float(shot, "LifeSpan");
    CHECK(prior_life > 0.f);
    set_launch();
    CHECK(call(world, weapon, "ResetProjectileInitPara", input));
    CHECK_EQ(world.get_float(shot, "LifeSpan"), prior_life);
    world.set_object(shot, "RigidBall", ball);
    set_launch();
    CHECK(call(world, weapon, "ResetProjectileInitPara", input));
    CHECK_EQ(world.get_float(shot, "LifeSpan"), 0.f);
    CHECK_EQ(world.get_vec(shot, "LastLocation").x, world.get_vec(shot, "Location").x);
}

TEST(w1_tv0045_cooked_aim_admission_and_pitch_limits) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "AimPermissionController");
    auto* camera = f->make("AliceGame.AlicePlayerCamera", nullptr, "AimPermissionCamera");
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "AimPermissionPawn");
    auto* input = f->make("AliceGame.AlicePlayerInput", controller, "AimPermissionInput");
    auto* walking = static_cast<State*>(f->lk.find("AliceGame.AlicePlayerController.PlayerWalking", "State"));
    CHECK(controller && camera && pawn && input && walking);
    if (!controller || !camera || !pawn || !input || !walking) return;
    f->vm->state_of(controller).state = walking;
    put_bool(controller, "bCinematicMode", true);
    put_bool(controller, "bEnterFPSByRSPress", false);
    CHECK(w.event(controller, "EnterFPSByRS"));
    CHECK(!w.get_bool(controller, "bEnterFPSByRSPress"));
    CHECK(w.script_state(controller)->state == walking);
    put_bool(controller, "bCinematicMode", false);
    put(controller, "PlayerCamera", camera);
    put(controller, "PlayerInput", input);
    put(controller, "MyAlicePawn", pawn);
    put(controller, "Pawn", pawn);
    put(pawn, "Controller", controller);
    put_bool(pawn, "bCanCombat", true);
    put_bool(pawn, "bCanAiming", true);
    put_bool(pawn, "bIsTurning", false);
    put_bool(pawn, "bInJumpPad", false);
    w.set_byte(pawn, "Physics", PHYS_Walking);
    for (const bool targeting : {false, true}) {
        put_bool(controller, "bTargetingModeActive", targeting);
        bool allowed = targeting;
        CHECK(w.event_parms(controller, "CanFirstPersonView", {}, [&](Function* fn, const uint8_t* result) {
            allowed = bool_get(fn->return_prop, result + fn->return_prop->offset);
        }));
        CHECK_EQ(allowed, !targeting);
    }
    for (const auto& pair : {std::pair{10000, 8977}, std::pair{59536, 60535}}) {
        const Rot3 view{pair.first, 731, 0};
        Rot3 limited{};
        CHECK(w.event_parms(controller, "LimitViewRotation", [&](Function* fn, uint8_t* parms) {
            std::memcpy(parms + fn->find_prop(names().make("ViewRotation"))->offset, &view, sizeof view);
            arg_float(-5000.f)(nullptr, parms + fn->find_prop(names().make("ViewPitchMin"))->offset);
            arg_float(8977.f)(nullptr, parms + fn->find_prop(names().make("ViewPitchMax"))->offset);
        }, [&](Function* fn, const uint8_t* result) {
            if (fn->return_prop)
                std::memcpy(&limited, result + fn->return_prop->offset, sizeof limited);
        }));
        CHECK_EQ(limited.pitch, pair.second);
        CHECK_EQ(limited.yaw, 731);
    }
}

TEST(w1_tv0045_pepper_first_person_uses_cached_pov_not_control_rotation) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "SnoutAimController");
    auto* camera = f->make("AliceGame.AlicePlayerCamera", nullptr, "SnoutAimCamera");
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "SnoutAimPawn");
    auto* weapon = f->make("AliceGame.EyeStaff", nullptr, "SnoutAimWeapon");
    auto* shot = f->make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "SnoutAimShot");
    auto* trace = f->make("AliceGame.PepperGrinderPrimaryProjectileTrace", shot, "SnoutAimTrace");
    auto* snout = f->make("AliceGame.FlyNoseActor", nullptr, "SnoutAimActor");
    auto* state = static_cast<State*>(f->lk.find("AliceGame.AlicePlayerController.FirstPersonView", "State"));
    CHECK(controller && camera && pawn && weapon && shot && trace && state && snout);
    if (!controller || !camera || !pawn || !weapon || !shot || !trace || !state || !snout) return;
    put(controller, "PlayerCamera", camera);
    put(controller, "AimingReticuleTarget", snout);
    put(pawn, "Controller", controller);
    put(weapon, "Instigator", pawn);
    put<Object*>(weapon, "Mesh", nullptr);
    put(shot, "MaxShotDist", 2000.f);
    put_bool(controller, "bFirstPersonViewActive", true);
    w.set_rot(controller, "Rotation", {8834, -27609, 0});
    const Args args{{[&](Property*, uint8_t* out) { put_object(out, shot); }}};
    w.set_vec(shot, "Location", {1, 2, 3});
    w.set_vec(shot, "Velocity", {10, 0, 0});
    put(shot, "ProjTrace", trace);
    CHECK(call(w, weapon, "ResetProjectileInitPara", args));
    CHECK_NEAR(w.get_vec(trace, "DestLocation").x, 2001.f, .01f);
    CHECK_EQ(w.get_vec(trace, "DestLocation").z, 3.f);

    f->vm->state_of(controller).state = state;
    put<Object*>(shot, "ProjTrace", nullptr);
    CHECK(call(w, weapon, "ResetProjectileInitPara", args));
    CHECK_EQ(w.get_vec(trace, "DestLocation").z, 3.f);
    put(shot, "ProjTrace", trace);

    auto* cache = prop(camera, "CameraCache");
    auto* pov = cache ? member(prop_struct_type(cache), "POV") : nullptr;
    auto* loc = pov ? member(prop_struct_type(pov), "Location") : nullptr;
    auto* rot = pov ? member(prop_struct_type(pov), "Rotation") : nullptr;
    CHECK(cache && pov && loc && rot);
    if (!cache || !pov || !loc || !rot) return;
    auto* data = camera->props + cache->offset + pov->offset;
    const Vec3 origin{0, 0, 100};
    std::memcpy(data + loc->offset, &origin, sizeof origin);
    for (const int pitch : {0, 8192}) {
        const Rot3 rotation{pitch, 0, 0};
        std::memcpy(data + rot->offset, &rotation, sizeof rotation);
        put(trace, "TargetEnemyActor", snout);
        CHECK(call(w, weapon, "ResetProjectileInitPara", args));
        const auto dest = w.get_vec(trace, "DestLocation");
        CHECK_NEAR(dest.x, pitch ? 1414.213562f : 2000.f, .1f);
        CHECK_EQ(dest.y, 0.f);
        CHECK_NEAR(dest.z, pitch ? 1514.213562f : 100.f, .1f);
        CHECK(!w.get_object(trace, "TargetEnemyActor"));
    }
}

TEST(w1_tv0045_snout_range_uses_only_admitted_strict_endpoints) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    auto& w = *f.world;
    register_audio_natives(*f.vm, w);
    auto* nose = f.make("AliceGame.FlyNoseActor", nullptr, "RangeNose");
    auto* primary = f.make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "NoseBullet");
    auto* other = f.make("AliceGame.AliceGameProjectile", nullptr, "OtherNoseBullet");
    auto* pawn = f.make("Engine.Pawn", nullptr, "NoseShooter");
    CHECK(nose && primary && other && pawn);
    if (!nose || !primary || !other || !pawn) return;
    w.adopt_streamed_level(nullptr, {nose});
    w.set_vec(nose, "Location", {});
    w.set_bool(nose, "bCollideActors", true);
    put<Object*>(nose, "CollisionComponent", nullptr);
    put<Object*>(nose, "CylinderComponent", nullptr);
    put(nose, "HitRangeDistance", 100.f);
    put(nose, "HitPerShot", 5.f);
    put(nose, "Health", 70.f);
    static int touches;
    touches = 0;
    const char* touch_path = "AliceGame.AliceGameProjectile.Touch";
    auto* touch = static_cast<Function*>(f.lk.find(touch_path, "Function"));
    CHECK(touch && f.vm->register_native(touch_path, [](Vm& vm, Frame&, Object* shot, uint8_t*) {
        CHECK(vm.world->get_bool(shot, "bAITouch"));
        ++touches;
    }));
    if (!touch) return;
    touch->func_flags |= FUNC_Native;
    touch->script.clear();
    for (auto* projectile : {primary, other}) {
        put(projectile, "Instigator", pawn);
        put(projectile, "CheckRadius", 205.f);
        w.set_byte(projectile, "Physics", PHYS_None);
    }
    const auto fire = [&](Object* shot, Vec3 from, Vec3 to, float dt) {
        w.set_vec(shot, "LastLocation", from);
        w.set_vec(shot, "Location", to);
        w.set_bool(shot, "bAITouch", false);
        tick_pepper_projectile(w, shot, dt);
    };
    constexpr float dt = 1.f / 60.f;
    const float cutoff = 100.f * dt * 60.240962982177734f;
    fire(primary, {-200, 0, 50}, {200, 0, 50}, dt);
    fire(primary, {}, {cutoff, 0, 0}, dt);
    fire(primary, {}, {}, 0.f);
    fire(primary, {}, {150, 0, 0}, dt);
    w.set_bool(nose, "bCollideActors", false);
    fire(primary, {}, {80, 0, 0}, dt);
    CHECK_EQ(touches, 0);
    CHECK_EQ(w.get_float(nose, "Health"), 70.f);
    w.set_bool(nose, "bCollideActors", true);
    fire(other, {}, {50, 0, 0}, dt);
    CHECK_EQ(touches, 1);
    CHECK_EQ(w.get_float(nose, "Health"), 70.f);
    fire(primary, {}, {150, 0, 0}, dt * 2.f);
    for (const auto& error : w.event_errors()) std::printf("    Snout callback: %s\n", error.first.c_str());
    CHECK(w.event_errors().empty());
    CHECK_EQ(touches, 2);
    CHECK_EQ(w.get_float(nose, "Health"), 65.f);
    for (int i = 0; i < 13; ++i) fire(primary, {}, {80, 0, 0}, dt);
    CHECK_EQ(touches, 15);
    CHECK_EQ(w.get_float(nose, "Health"), 0.f);
    CHECK_EQ(w.get_float(nose, "StopHitTime"), 0.f);
    CHECK(w.script_state(nose) && w.script_state(nose)->state &&
          w.script_state(nose)->state->name == names().make("ChargeState"));
}

TEST(w1_tv0045_fight_dead_hides_before_the_lock_veto) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameBolterflyPawn", nullptr, "FightDeadFly");
    CHECK(pawn);
    if (!pawn) return;
    put_bool(pawn, "bCollideActors", true);
    put_bool(pawn, "bBlockActors", false);
    for (const unsigned word : {0u, 4u, 2u, 6u, 8u, 14u}) {
        put_bool(pawn, "bHidden", false);
        put_bool(pawn, "bCanBeLockedOn", word & 4);
        put_bool(pawn, "bLockedOn", word & 2);
        put_bool(pawn, "bInDeathRagdoll", word & 8);
        CHECK_EQ(npc_prepare_fight_dead_notification(w, pawn), (word & 6) != 6);
        CHECK(w.get_bool(pawn, "bHidden"));
        CHECK(w.get_bool(pawn, "bCollideActors"));
        CHECK(!w.get_bool(pawn, "bBlockActors"));
    }
    CHECK(w.event(pawn, "OnNotLockedOn"));
    CHECK(!w.get_bool(pawn, "bLockedOn"));
    CHECK(npc_prepare_fight_dead_notification(w, pawn));
}

TEST(w1_tv0034_base_trace_finalizes_with_or_without_a_socket) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* player = f->make("Engine.Pawn", nullptr, "TraceInstigator");
    auto* weapon = f->make("AliceGame.EyeStaff", nullptr, "TraceWeapon");
    auto* trace = f->make("AliceGame.AliceGameProjectileTrace", nullptr, "TraceInit");
    auto* projectile = f->make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "TraceProjectile");
    CHECK(player && weapon && trace && projectile);
    if (!player || !weapon || !trace || !projectile) return;
    world.set_object(weapon, "Instigator", player);
    put<Object*>(weapon, "Mesh", nullptr);

    world.set_bool(trace, "bInRebounding", true);
    world.set_bool(trace, "bAlwaysMaxShotDistance", true);
    world.set_bool(trace, "bNoXYAcceleration", true);
    world.set_bool(trace, "bNeedUpdateAccelarationWhenInit", true);
    world.set_float(trace, "FlightTime", 7.f);
    init_projectile_trace(*f->vm, trace, weapon, nullptr, 5000.f);
    CHECK(!world.get_bool(trace, "bInRebounding"));
    CHECK(world.get_bool(trace, "bAlwaysMaxShotDistance"));
    CHECK(world.get_bool(trace, "bNoXYAcceleration"));
    CHECK(world.get_bool(trace, "bNeedUpdateAccelarationWhenInit"));
    CHECK_EQ(world.get_float(trace, "FlightTime"), 7.f);

    const auto set_trace = [&](Vec3 velocity, Vec3 dest, float speed) {
        world.set_vec(projectile, "Location", {});
        world.set_vec(projectile, "Velocity", velocity);
        world.set_vec(projectile, "Acceleration", {10.f, 0.f, 0.f});
        world.set_vec(trace, "DestLocation", dest);
        world.set_float(trace, "RefSpeed", speed);
        world.set_bool(trace, "bNoXYAcceleration", false);
        world.set_bool(trace, "bNeedUpdateAccelarationWhenInit", false);
        world.set_bool(projectile, "bPersistentProjectile", false);
    };
    set_trace({5000, 0, 0}, {5000, 0, 0}, 5000.f);
    world.set_bool(trace, "bAlwaysMaxShotDistance", false);
    init_projectile_trace(*f->vm, trace, weapon, projectile, 5000.f);
    CHECK_EQ(world.get_vec(projectile, "Velocity").x, 5000.f);
    CHECK_EQ(world.get_vec(projectile, "Acceleration").x, 0.f);
    CHECK_EQ(world.get_float(trace, "FlightTime"), 1.f);
    CHECK_EQ(world.get_float(projectile, "LifeSpan"), 1.2f);

    world.set_bool(trace, "bAlwaysMaxShotDistance", true);
    world.set_object(trace, "TargetEnemyActor", player);
    init_projectile_trace(*f->vm, trace, weapon, projectile, 10000.f);
    CHECK(world.get_object(trace, "TargetEnemyActor") == player);
    CHECK_EQ(world.get_vec(trace, "DestLocation").x, 5000.f);
    CHECK_EQ(world.get_float(projectile, "LifeSpan"), 3.f);

    set_trace({3, 0, 0}, {10, 4, 0}, 3.f);
    world.set_bool(trace, "bNoXYAcceleration", true);
    init_projectile_trace(*f->vm, trace, weapon, projectile, 6.f);
    CHECK_EQ(world.get_vec(trace, "DestLocation").x, 6.f);
    CHECK_EQ(world.get_vec(trace, "DestLocation").y, 0.f);
    CHECK_EQ(world.get_float(trace, "FlightTime"), 2.f);
    CHECK_EQ(world.get_float(projectile, "LifeSpan"), 2.2f);

    set_trace({3, 4, 0}, {10, 0, 0}, 5.f);
    world.set_bool(trace, "bNeedUpdateAccelarationWhenInit", true);
    init_projectile_trace(*f->vm, trace, weapon, projectile, 100.f);
    CHECK_NEAR(world.get_vec(projectile, "Velocity").x, 5.f, .00001f);
    CHECK_NEAR(world.get_vec(projectile, "Velocity").y, 6.666667f, .00001f);
    CHECK_NEAR(world.get_vec(projectile, "Acceleration").x, 0.f, .00001f);
    CHECK_NEAR(world.get_vec(projectile, "Acceleration").y, -6.666667f, .00001f);
    CHECK_EQ(world.get_float(trace, "FlightTime"), 2.f);
    CHECK_EQ(world.get_float(projectile, "LifeSpan"), 4.f);

    set_trace({-3, 4, 0}, {10, 0, 0}, 5.f);
    world.set_bool(projectile, "bPersistentProjectile", true);
    world.set_float(projectile, "LifeSpan", 7.f);
    init_projectile_trace(*f->vm, trace, weapon, projectile, 10.f);
    CHECK_EQ(world.get_vec(projectile, "Velocity").x, -3.f);
    CHECK_EQ(world.get_vec(projectile, "Velocity").y, 4.f);
    CHECK_EQ(world.get_float(trace, "FlightTime"), 2.f);
    CHECK_EQ(world.get_float(projectile, "LifeSpan"), 7.f);
    CHECK_EQ(world.get_vec(projectile, "Acceleration").x, 0.f);
}

TEST(w1_tv0034_pepper_socket_launch_and_derived_relocation) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    World& world = *f.world;
    auto* weapon = f.make("AliceGame.EyeStaff", nullptr, "SocketTraceWeapon");
    auto* player = f.make("Engine.Pawn", nullptr, "SocketInstigator");
    auto* mesh = f.make("Engine.SkeletalMeshComponent", weapon, "SocketTraceMesh");
    auto* projectile = f.make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "SocketTraceProjectile");
    auto* trace = f.make("AliceGame.PepperGrinderPrimaryProjectileTrace", projectile, "SocketTrace");
    CHECK(weapon && player && mesh && projectile && trace);
    if (!weapon || !player || !mesh || !projectile || !trace) return;
    world.set_object(weapon, "Instigator", player);
    put(weapon, "Mesh", mesh);
    world.set_byte(weapon, "WeaponPositionType", 0);
    world.set_name(weapon, "RangeAttackSocket", names().make("RangeRefSocket"));
    world.set_name(trace, "ReplacedFireSocket", names().make("Weapon_Muzzle3"));
    world.set_float(trace, "RefSpeed", 5000.f);
    world.set_bool(projectile, "bCollideWorld", false);
    world.set_object(projectile, "ProjTrace", trace);
    world.set_vec(projectile, "Location", {20, 0, 0});
    world.set_vec(projectile, "Velocity", {5000, 0, 0});
    world.set_vec(trace, "DestLocation", {10020, 0, 0});

    static std::vector<Name> socket_queries;
    static Rot3 base_socket_rotation{};
    socket_queries.clear();
    base_socket_rotation = {};
    CHECK(f.vm->register_native("Engine.SkeletalMeshComponent.GetSocketWorldLocationAndRotation",
        [](Vm& vm, Frame& frame, Object*, uint8_t* result) {
            const Name socket = vm.get_name(frame);
            uint8_t scratch_location[sizeof(Vec3)]{};
            uint8_t scratch_rotation[sizeof(Rot3)]{};
            auto* location = vm.get_ref(frame, scratch_location);
            auto* rotation = vm.get_ref(frame, scratch_rotation);
            vm.get_int(frame);
            vm.finish(frame);
            socket_queries.push_back(socket);
            const bool base = socket == names().make("RangeRefSocket");
            const bool muzzle = socket == names().make("Weapon_Muzzle3");
            if (base || muzzle) {
                put_vec(location, base ? Vec3{50, 0, 0} : Vec3{-16.46748f, 1.5f, -2.5f});
                put_rot(rotation, base_socket_rotation);
            }
            amr::put_bool(result, base || muzzle);
        }));
    init_projectile_trace(*f.vm, trace, weapon, projectile, 10000.f);
    CHECK_EQ(world.get_vec(projectile, "Location").x, 50.f);
    CHECK_EQ(world.get_vec(projectile, "Velocity").x, 5000.f);
    CHECK_NEAR(world.get_float(trace, "FlightTime"), 1.994f, .00001f);
    CHECK_NEAR(world.get_float(projectile, "LifeSpan"), 3.994f, .00001f);
    relocate_pepper_projectile(*f.vm, trace, weapon, projectile);
    CHECK_NEAR(world.get_vec(projectile, "Location").x, -16.46748f, .00001f);
    CHECK_EQ(world.get_vec(projectile, "Location").y, 1.5f);
    CHECK_EQ(world.get_vec(projectile, "Location").z, -2.5f);
    const std::vector<Name> expected{names().make("RangeRefSocket"), names().make("Weapon_Muzzle3")};
    CHECK(socket_queries == expected);
    CHECK_NEAR(world.get_float(trace, "FlightTime"), 1.994f, .00001f);

    world.set_vec(projectile, "LastLocation", world.get_vec(projectile, "Location"));
    world.set_byte(projectile, "Physics", 6);
    tick_pepper_projectile(world, projectile, .02f);
    CHECK_NEAR(world.get_vec(projectile, "Location").x, 83.53252f, .00001f);
    CHECK_NEAR(world.get_vec(projectile, "LastLocation").x, 83.53252f, .00001f);
    CHECK_NEAR(world.get_float(trace, "FlightTime"), 1.974f, .00001f);

    world.set_bool(trace, "bAlwaysMaxShotDistance", true);
    world.set_object(trace, "TargetEnemyActor", player);
    world.set_vec(trace, "DestLocation", {50, 100, 0});
    init_projectile_trace(*f.vm, trace, weapon, projectile, 5000.f);
    CHECK(!world.get_object(trace, "TargetEnemyActor"));
    CHECK_EQ(world.get_vec(trace, "DestLocation").y, 5000.f);
    CHECK_EQ(world.get_vec(projectile, "Velocity").y, 5000.f);
    CHECK_EQ(world.get_float(trace, "FlightTime"), 1.f);
    CHECK_EQ(world.get_float(projectile, "LifeSpan"), 1.2f);

    world.set_byte(trace, "ProjInitType", 1);
    world.set_bool(trace, "bAlwaysMaxShotDistance", false);
    world.set_float(trace, "AngleToleranceXY", 0.f);
    world.set_float(trace, "AngleToleranceZ", 0.f);
    base_socket_rotation = {0, 16384, 0};
    init_projectile_trace(*f.vm, trace, weapon, projectile, 5000.f);
    CHECK_EQ(world.get_rot(projectile, "Rotation").yaw, 16384);
    CHECK_NEAR(world.get_vec(projectile, "Velocity").y, 5000.f, .001f);
    CHECK_EQ(world.get_float(trace, "FlightTime"), 1.f);

    world.set_name(trace, "ReplacedFireSocket", names().make("MissingSocket"));
    relocate_pepper_projectile(*f.vm, trace, weapon, projectile);
    CHECK_EQ(world.get_vec(projectile, "Location").x, 50.f);
    CHECK_EQ(world.get_float(trace, "FlightTime"), 1.f);

    world.set_float(trace, "FlightTime", .01f);
    world.set_byte(projectile, "Physics", PHYS_None);
    tick_pepper_projectile(world, projectile, .02f);
    CHECK_EQ(world.get_float(trace, "FlightTime"), -.01f);
    CHECK_EQ(world.get_vec(projectile, "Location").x, 50.f);
}

TEST(w1_tv0034_projectile_tracker_preserves_depleted_rows_and_float_threshold) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* projectile = f->make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "TrackerClockShot");
    auto* tracker = f->make("AliceGame.AttackActorInfo", projectile, "TrackerClock");
    CHECK(projectile && tracker);
    if (!projectile || !tracker) return;
    world.set_object(projectile, "RangeAttackActorList", tracker);
    world.set_byte(projectile, "Physics", PHYS_None);
    Struct* type = nullptr;
    CHECK(link(tracker, "AttackPawnList", 4, &type));
    auto* remaining = member(type, "LeftTriggerCount");
    auto* cooldown = member(type, "LeftRetriggerTime");
    CHECK(remaining && cooldown);
    if (!remaining || !cooldown) return;

    constexpr float input_clock[] = {.125f, .03125f, .125f, .0001f, 0.00010000000474974513f};
    constexpr int32_t count[] = {2, 1, 0, 1, 1};
    for (int32_t i = 0; i < 5; ++i) {
        auto* entry = link(tracker, "AttackPawnList", i, &type);
        std::memcpy(entry + remaining->offset, &count[i], sizeof count[i]);
        std::memcpy(entry + cooldown->offset, &input_clock[i], sizeof input_clock[i]);
    }
    const auto clock = [&](int32_t index) {
        float value;
        const auto* entry = link(tracker, "AttackPawnList", index, &type);
        std::memcpy(&value, entry + cooldown->offset, sizeof value);
        return value;
    };
    tick_pepper_projectile(world, projectile, 0.f);
    CHECK_EQ(clock(3), -1.f);
    CHECK_EQ(clock(4), input_clock[4]);
    tick_pepper_projectile(world, projectile, .03125f);
    CHECK_EQ(clock(0), .09375f);
    CHECK_EQ(clock(1), -1.f);
    CHECK_EQ(clock(2), .125f);
    CHECK_EQ(get<ScriptArray>(tracker, "AttackPawnList").num, 5);
}

TEST(w1_tv0034_projectile_contacts_use_the_travelled_segment) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    World& world = *f.world;
    register_engine_actor_natives(*f.vm, world);
    Object* attacker = f.make("AliceGame.AlicePawn", nullptr, "PepperContactInstigator");
    Object* controller = f.make("AliceGame.AlicePlayerController", nullptr, "PepperContactController");
    auto* projectile = f.make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "PepperContactShot");
    auto* tracker = f.make("AliceGame.AttackActorInfo", projectile, "PepperContactTracker");
    auto* type = f.lk.find_class("AliceGame.AliceGameBolterflyPawn");
    std::string error;
    auto* fly = world.spawn(type, nullptr, {}, {50, 0, 0}, {}, nullptr, &error);
    auto* hive = world.spawn(f.lk.find_class("AliceGame.GameBreakableActor"), nullptr, {},
                             {65, 0, 0}, {}, nullptr, &error);
    auto* cylinder = f.make("Engine.CylinderComponent", fly, "ContactFlyCylinder");
    auto* box = f.make("Engine.CylinderComponent", hive, "ContactHiveComponent");
    auto* damage_type = f.lk.find_class("AliceGame.DmgType_EyeStaff_RangeProjectile");
    CHECK(attacker && controller && projectile && tracker && fly && hive && cylinder && box);
    CHECK(damage_type);
    if (!attacker || !controller || !projectile || !tracker || !fly || !hive || !cylinder || !box) return;
    world.set_object(projectile, "Instigator", attacker);
    world.set_object(attacker, "Controller", controller);
    world.set_object(projectile, "RangeAttackActorList", tracker);
    world.set_float(projectile, "CheckRadius", 10.f);
    world.set_float(projectile, "Damage", 3.75f);
    put(projectile, "MyDamageType", damage_type);
    world.set_float(projectile, "RadiusAttackRetrigerTime", 0.1f);
    put(projectile, "RadiusAttackMaxTriggerCount", int32_t(1));
    world.set_byte(projectile, "Physics", PHYS_None);
    world.set_vec(projectile, "Velocity", {5000, 0, 0});

    put(fly, "CollisionComponent", cylinder);
    put(fly, "CylinderComponent", cylinder);
    put(hive, "CollisionComponent", box);
    world.set_float(cylinder, "CollisionRadius", 5.f);
    world.set_float(cylinder, "CollisionHeight", 5.f);
    world.set_float(box, "CollisionRadius", 5.f);
    world.set_float(box, "CollisionHeight", 5.f);
    world.set_byte(fly, "PawnDamageCollisionModeFilter", 0);
    world.set_bool(fly, "bCollideActors", true);
    world.set_bool(hive, "bCollideActors", true);
    world.set_bool(hive, "bCanBreakByAlice", true);

    // Keep callbacks at the real script entry points while observing their order.
    static std::vector<std::pair<std::string, Object*>> events;
    static Vec3 hive_hit;
    static int32_t last_damage = 0;
    static Object* last_damage_type = nullptr;
    static Object* last_controller = nullptr;
    static Object* last_causer = nullptr;
    events.clear();
    const auto install = [&](const char* path, NativeFn handler) {
        auto* fn = static_cast<Function*>(f.lk.find(path, "Function"));
        CHECK(fn && f.vm->register_native(path, handler));
        if (fn) {
            fn->func_flags |= FUNC_Native;
            fn->script.clear();
        }
    };
    install("AliceGame.AliceGameProjectile.Touch", [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
        Object* other = vm.get_object(frame);
        CHECK(vm.world->get_bool(receiver, "bAITouch"));
        events.emplace_back("touch", other);
    });
    const auto damage = [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
        last_damage = vm.get_int(frame);
        last_controller = vm.get_object(frame);
        vm.get_struct(frame, &hive_hit, sizeof hive_hit);
        Vec3 momentum;
        vm.get_struct(frame, &momentum, sizeof momentum);
        last_damage_type = vm.get_object(frame);
        if (const auto* causer = frame.node->find_prop(names().make("DamageCauser")))
            std::memcpy(&last_causer, frame.locals + causer->offset, sizeof last_causer);
        CHECK(vm.world);
        events.emplace_back("damage", receiver);
    };
    install("AliceGame.AliceGameKynapsePawn.TakeDamage", damage);
    install("AliceGame.GameBreakableActor.TakeDamage", damage);

    GeometryCollisionWorld geometry;
    geometry.geometry.add_box({65, 0, 0}, {5, 5, 5}, hive, box);
    geometry.geometry.finalize();
    CollisionWorld* previous = collision_world();
    set_collision_world(&geometry);
    world.set_vec(projectile, "LastLocation", {0, 0, 0});
    world.set_vec(projectile, "Location", {100, 0, 0});
    tick_pepper_projectile(world, projectile, 0.f);
    const std::vector<std::pair<std::string, Object*>> expected{
        {"touch", fly}, {"damage", fly}, {"damage", hive}, {"touch", hive}
    };
    CHECK(events == expected);
    CHECK_EQ(last_damage, 3);
    CHECK(last_damage_type == damage_type);
    CHECK(last_controller == controller);
    CHECK(last_causer == projectile);
    CHECK_NEAR(hive_hit.x, 60.f, .0001f);
    CHECK_EQ(world.get_vec(projectile, "LastLocation").x, 100.f);
    CHECK_EQ(get<ScriptArray>(tracker, "AttackPawnList").num, 1);
    CHECK_EQ(get<ScriptArray>(tracker, "AttackActorList").num, 0);
    Struct* row_type = nullptr;
    const auto* hit_row = link(tracker, "AttackPawnList", 0, &row_type);
    const auto* count = member(row_type, "LeftTriggerCount");
    int32_t charges = -1;
    if (hit_row && count) std::memcpy(&charges, hit_row + count->offset, sizeof charges);
    CHECK_EQ(charges, 0);

    // The fly is depleted and the hive's line test is exactly at the endpoint.
    events.clear();
    world.set_vec(projectile, "LastLocation", {0, 0, 0});
    world.set_vec(projectile, "Location", {60, 0, 0});
    tick_pepper_projectile(world, projectile, .1f);
    CHECK(events.empty());
    set_collision_world(previous);
}

TEST(w1_tv0034_world_hit_wall_preserves_one_final_range_pass) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    auto& world = *f.world;
    Object* attacker = f.make("AliceGame.AlicePawn", nullptr, "WallInstigator");
    auto* projectile = f.make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "WallShot");
    CHECK(attacker && projectile);
    if (!attacker || !projectile) return;
    world.set_object(projectile, "Instigator", attacker);
    world.set_bool(projectile, "bCollideWorld", true);
    world.set_bool(projectile, "bInExplodeDamage", false);
    world.set_bool(projectile, "bNeedRangeAttackWhenExplode", false);
    world.set_byte(projectile, "Physics", 6);
    world.set_vec(projectile, "Velocity", {5000, 0, 0});
    world.set_vec(projectile, "Location", {});
    world.set_vec(projectile, "LastLocation", {});
    world.set_float(projectile, "MaxSpeed", 100.f);

    static int hit_wall = 0;
    hit_wall = 0;
    auto* super_hit_wall = static_cast<Function*>(f.lk.find("Engine.Projectile.HitWall", "Function"));
    CHECK(super_hit_wall && f.vm->register_native("Engine.Projectile.HitWall",
        [](Vm& vm, Frame& frame, Object* projectile, uint8_t*) {
            Vec3 normal;
            vm.get_struct(frame, &normal, sizeof normal);
            vm.get_object(frame);
            vm.get_object(frame);
            vm.finish(frame);
            CHECK(vm.world->get_bool(projectile, "bNeedRangeAttackWhenExplode"));
            CHECK(normal.x < -.9f);
            ++hit_wall;
            // The vector supplies the post-Explode radius mode.
            vm.world->set_bool(projectile, "bInExplodeDamage", true);
            vm.world->set_byte(projectile, "Physics", PHYS_None);
        }));
    if (!super_hit_wall) return;
    super_hit_wall->func_flags |= FUNC_Native;
    super_hit_wall->script.clear();

    GeometryCollisionWorld geometry;
    geometry.geometry.add_box({65, 0, 0}, {5, 50, 50});
    geometry.geometry.finalize();
    CollisionWorld* previous = collision_world();
    set_collision_world(&geometry);
    tick_pepper_projectile(world, projectile, .02f);
    CHECK_EQ(hit_wall, 1);
    CHECK(!world.get_bool(projectile, "bNeedRangeAttackWhenExplode"));
    CHECK_EQ(world.get_vec(projectile, "Velocity").x, 5000.f);
    CHECK_EQ(world.get_vec(projectile, "LastLocation").x, world.get_vec(projectile, "Location").x);
    tick_pepper_projectile(world, projectile, .02f);
    CHECK_EQ(hit_wall, 1);
    set_collision_world(previous);
}

TEST(w1_tv0033_projectile_physical_start_uses_the_cooked_backoff) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* weapon = f->make("Engine.Weapon", nullptr, "ProjectileStartWeapon");
    auto* pawn = f->make("Engine.Pawn", nullptr, "ProjectileStartPawn");
    auto* cylinder = f->make("Engine.CylinderComponent", pawn, "Cylinder");
    CHECK(weapon && pawn && cylinder);
    if (!weapon || !pawn || !cylinder) return;

    auto start = [&](Vec3 aim) {
        Vec3 point{};
        CHECK(call(world, weapon, "GetPhysicalFireStartLoc",
            Args{{[&](Property* param, uint8_t* out) {
                CHECK(param->pk == PropKind::Struct);
                put_vec(out, aim);
            }}}, reinterpret_cast<uint8_t*>(&point), sizeof point));
        return point;
    };
    put(weapon, "Location", Vec3{100, 200, 300});
    CHECK_EQ(start({1, 0, 0}).x, 100.f);

    put(weapon, "Instigator", pawn);
    put(weapon, "FireOffset", Vec3{150, 0, 10});
    put(pawn, "Location", Vec3{});
    put(pawn, "Rotation", Rot3{});
    put(pawn, "BaseEyeHeight", 0.f);
    put(pawn, "CylinderComponent", cylinder);
    put(cylinder, "CollisionRadius", 50.f);
    put(cylinder, "Translation", Vec3{});
    auto* physical = f->vm->find_function(weapon, names().make("GetPhysicalFireStartLoc"));
    CHECK(physical && f->vm->native_of(physical));
    if (!physical || !f->vm->native_of(physical)) return;
    const uint8_t omitted_argument[] = {EX_EndFunctionParms};
    Frame frame;
    frame.object = weapon;
    frame.node = physical;
    frame.code = omitted_argument;
    frame.code_size = sizeof omitted_argument;
    Vec3 muzzle{};
    f->vm->native_of(physical)(*f->vm, frame, weapon, reinterpret_cast<uint8_t*>(&muzzle));
    CHECK_EQ(muzzle.x, 150.f);
    CHECK_EQ(muzzle.y, 0.f);
    CHECK_EQ(muzzle.z, 10.f);
    const Vec3 pulled = start({1, 0, 0});
    CHECK_EQ(pulled.x, 0.f);
    CHECK_EQ(pulled.y, 0.f);
    CHECK_EQ(pulled.z, 10.f);
    const Vec3 corrected = start({-1, 0, 0});
    CHECK_NEAR(corrected.x, 48.f, .0001f);
    CHECK_EQ(corrected.y, 0.f);
    CHECK_EQ(corrected.z, 10.f);
}

// TV-0030 pickup-default-level-and-close, from Open Success onwards. The
// loaded sequence supplies the movie objects, found argument and FSCommand.
TEST(w1_tv0030_vot06_weapon_announcement_closes_into_the_pepper_chalkboard) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) {
        amrtest::skip("VoT_06 level package directory is not configured");
        return;
    }
    std::string error;
    auto level = Package::load_file(std::string(dir) + "/Chapter1_W1_VoT_06_S.upk", &error);
    CHECK(level);
    if (!level) return;
    Package* cooked = level.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(level)));
    if (!fixture.ok) return;
    Object* announcement = fixture.lk.resolve(cooked, 91);
    Object* pepper = fixture.lk.resolve(cooked, 90);
    Object* float_cycle = fixture.lk.resolve(cooked, 89);
    Object* close_event = fixture.lk.resolve(cooked, 93);
    CHECK(announcement && pepper && float_cycle && close_event);
    if (!announcement || !pepper || !float_cycle || !close_event) return;

    Kismet k(fixture.lk, *fixture.vm, *fixture.world);
    k.set_tutorial_standin(true);
    CHECK(k.adopt_sequence(announcement->outer, nullptr));
    CHECK(k.activate_input(announcement, 0));
    const auto tick = [&](int steps) {
        for (int i = 0; i < steps; ++i) {
            fixture.world->tick(1.f / 30.f);
            k.tick(1.f / 30.f);
        }
    };
    tick(2);
    CHECK(!k.gfx_key_up(13));
    tick(16);
    CHECK(!k.gfx_key_up(9));
    CHECK(k.gfx_key_up(13));
    tick(2);
    CHECK_EQ(get<int32_t>(close_event, "TriggerCount"), 1);
    CHECK_EQ(k.op_class_counts().at("GFxUI.GFxAction_OpenMovie"), 2);
    CHECK(!k.gfx_key_up(27)); // Pepper chalkboard is still fading in.
    tick(16);
    CHECK(k.gfx_key_up(27)); // No authored subscriber is required.
    CHECK(!k.gfx_key_up(13));
    CHECK_EQ(k.op_class_counts().at("GFxUI.GFxAction_OpenMovie"), 2);
}

TEST(w1_jump_gravity_uses_cached_world_gravity_and_volume_override) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* info = world.world_info();
    Object* pawn = f->make("Engine.Pawn", nullptr, "JumpGravityPawn");
    Object* volume = f->make("Engine.GravityVolume", nullptr, "JumpGravityVolume");
    CHECK(info && pawn && volume);
    if (!info || !pawn || !volume) return;

    const float prior_world = world.get_float(info, "WorldGravityZ");
    const float prior_global = world.get_float(info, "GlobalGravityZ");
    const float prior_default = world.get_float(info, "DefaultGravityZ");
    const float prior_scaling = world.get_float(info, "RBPhysicsGravityScaling");
    const auto gravity = [&] {
        float value = 0.f;
        CHECK(call(world, pawn, "GetGravityZ", {}, reinterpret_cast<uint8_t*>(&value), sizeof value));
        return value;
    };

    world.set_float(info, "WorldGravityZ", 0.f);
    world.set_float(info, "GlobalGravityZ", 0.f);
    world.set_float(info, "DefaultGravityZ", -750.f);
    CHECK_EQ(gravity(), -750.f);
    world.set_float(info, "GlobalGravityZ", -920.f);
    CHECK_EQ(gravity(), -750.f);
    world.set_float(info, "WorldGravityZ", 0.f);
    CHECK_EQ(gravity(), -920.f);

    world.set_object(pawn, "PhysicsVolume", volume);
    world.set_float(volume, "GravityZ", 0.f);
    CHECK_EQ(gravity(), 0.f);
    world.set_float(volume, "GravityZ", -250.f);
    CHECK_EQ(gravity(), -250.f);
    world.set_byte(pawn, "Physics", 10);
    world.set_float(info, "RBPhysicsGravityScaling", 0.5f);
    CHECK_EQ(gravity(), -125.f);

    world.set_float(info, "WorldGravityZ", prior_world);
    world.set_float(info, "GlobalGravityZ", prior_global);
    world.set_float(info, "DefaultGravityZ", prior_default);
    world.set_float(info, "RBPhysicsGravityScaling", prior_scaling);
}

TEST(w1_sphinx_loop_particle_uses_cooked_slots_through_pawn_destruction) {
    Fixture* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameBolterflyPawn", nullptr, "LoopParticlePawn");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "LoopParticleMesh");
    auto* particle = f->make("Engine.ParticleSystem", nullptr, "LoopParticleTemplate");
    CHECK(pawn && mesh && particle);
    if (!pawn || !mesh || !particle) return;

    Struct* attachment_type = nullptr;
    auto* attachment = link(pawn, "NPCAttachmentComponentsArray", 0, &attachment_type);
    auto* mesh_field = member(attachment_type, "CurrentAttachmentMeshComponent");
    Struct* slot_type = nullptr;
    auto* slot = link(pawn, "LoopParticles", 0, &slot_type);
    auto* template_field = member(slot_type, "LoopPS");
    auto* scale_field = member(slot_type, "DrawScale");
    auto* cache_field = member(slot_type, "LoopPSComponent");
    CHECK(attachment && mesh_field && slot && template_field && scale_field && cache_field);
    if (!attachment || !mesh_field || !slot || !template_field || !scale_field || !cache_field) return;
    std::memcpy(attachment + mesh_field->offset, &mesh, sizeof mesh);
    std::memcpy(slot + template_field->offset, &particle, sizeof particle);
    const float authored_scale = -2.f;
    std::memcpy(slot + scale_field->offset, &authored_scale, sizeof authored_scale);
    const auto cached_component = [&] {
        Object* component = nullptr;
        std::memcpy(&component, slot + cache_field->offset, sizeof component);
        return component;
    };

    CHECK(npc_toggle_loop_particle(world, pawn, -1, true));
    CHECK(npc_toggle_loop_particle(world, pawn, 1, true));
    CHECK(npc_toggle_loop_particle(world, pawn, 0, false));
    CHECK(!cached_component());
    CHECK(npc_toggle_loop_particle(world, pawn, 0, true));
    Object* const component = cached_component();
    CHECK(component);
    if (!component) return;
    CHECK(component->outer == pawn);
    CHECK(world.get_object(component, "Template") == particle);
    CHECK_EQ(world.get_float(component, "Scale"), 1.f);
    CHECK(world.get_bool(component, "bIsActive"));
    CHECK(world.get_bool(component, "bJustAttached"));

    CHECK(npc_toggle_loop_particle(world, pawn, 0, false));
    CHECK(cached_component() == component);
    CHECK(world.get_bool(component, "bWasDeactivated"));
    CHECK(world.get_bool(component, "bSuppressSpawning"));
    CHECK(npc_toggle_loop_particle(world, pawn, 0, true));
    CHECK(cached_component() == component);
    CHECK(!world.get_bool(component, "bWasDeactivated"));

    world.set_skeletal_attachment(component, mesh, names().make("FixtureSocket"));
    CHECK(world.event(pawn, "Destroyed"));
    CHECK(!cached_component());
    CHECK(world.get_bool(component, "bWasDeactivated"));
    CHECK(!world.skeletal_attachment(component).parent);
}

TEST(w1_tv0033_loop_sound_restarts_and_releases_components) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    auto& world = *f.world;
    Object* pawn = f.make("AliceGame.AliceGameBolterflyPawn", nullptr, "LoopSoundPawn");
    Object* live_mesh = f.make("Engine.SkeletalMeshComponent", pawn, "LoopSoundLiveMesh");
    Object* drop_mesh = f.make("Engine.SkeletalMeshComponent", pawn, "LoopSoundDropMesh");
    Object* drop = f.make("AliceGame.AliceGameDropActor", pawn, "LoopSoundDrop");
    Object* cue = f.make("Engine.SoundCue", nullptr, "LoopSoundCue");
    Object* replacement = f.make("Engine.SoundCue", nullptr, "ReplacementLoopSound");
    CHECK(pawn && live_mesh && drop_mesh && drop && cue && replacement);
    if (!pawn || !live_mesh || !drop_mesh || !drop || !cue || !replacement) return;

    enum class Call { AttachSocket, AttachActor, Stop, FadeIn, FadeOut, Detach };
    struct Record {
        Call operation;
        Object* receiver;
        Object* component = nullptr;
        Object* cue_at_call = nullptr;
        float duration = 0.f;
        float volume = 0.f;
    };
    static std::vector<Record> calls;
    calls.clear();
    CHECK(f.vm->register_native("Engine.SkeletalMeshComponent.AttachComponentToSocket",
        [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
            Object* component = vm.get_object(frame);
            const Name socket = vm.get_name(frame);
            vm.finish(frame);
            CHECK(socket == names().make("LockSocket"));
            calls.push_back({Call::AttachSocket, receiver, component});
        }));
    CHECK(f.vm->register_native("Engine.Actor.AttachComponent",
        [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
            auto* component = vm.get_object(frame);
            vm.finish(frame);
            calls.push_back({Call::AttachActor, receiver, component});
        }));
    CHECK(f.vm->register_native("Engine.Actor.DetachComponent",
        [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
            auto* component = vm.get_object(frame);
            vm.finish(frame);
            calls.push_back({Call::Detach, receiver, component});
        }));
    CHECK(f.vm->register_native("Engine.AudioComponent.Stop",
        [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
            vm.finish(frame);
            calls.push_back({Call::Stop, receiver, receiver, vm.world->get_object(receiver, "SoundCue")});
        }));
    CHECK(f.vm->register_native("Engine.AudioComponent.FadeIn",
        [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
            const float duration = vm.get_float(frame);
            const float volume = vm.get_float(frame);
            vm.finish(frame);
            calls.push_back({Call::FadeIn, receiver, receiver,
                             vm.world->get_object(receiver, "SoundCue"), duration, volume});
        }));
    CHECK(f.vm->register_native("Engine.AudioComponent.FadeOut",
        [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
            const float duration = vm.get_float(frame);
            const float volume = vm.get_float(frame);
            vm.finish(frame);
            calls.push_back({Call::FadeOut, receiver, receiver,
                             vm.world->get_object(receiver, "SoundCue"), duration, volume});
        }));

    Struct* attachment_type = nullptr;
    auto* attachment = link(pawn, "NPCAttachmentComponentsArray", 0, &attachment_type);
    const auto* mesh_field = member(attachment_type, "CurrentAttachmentMeshComponent");
    const auto* drop_field = member(attachment_type, "CurrentDropActor");
    Struct* slot_type = nullptr;
    CHECK(link(pawn, "LoopSounds", 2, &slot_type));
    const auto* sound_field = member(slot_type, "LoopSound");
    const auto* socket_field = member(slot_type, "SocketName");
    const auto* index_field = member(slot_type, "AttachComponentIndex");
    const auto* cache_field = member(slot_type, "LoopSoundComponent");
    const auto* enable_field = member(slot_type, "bEnable");
    CHECK(attachment && mesh_field && drop_field && sound_field && socket_field && index_field &&
          cache_field && enable_field);
    if (!attachment || !mesh_field || !drop_field || !sound_field || !socket_field || !index_field ||
        !cache_field || !enable_field) return;
    const auto set_meshes = [&](Object* attached, Object* dropped) {
        std::memcpy(attachment + mesh_field->offset, &attached, sizeof attached);
        std::memcpy(attachment + drop_field->offset, &dropped, sizeof dropped);
    };
    put(drop, "SkelComp", drop_mesh);
    const auto row = [&](int index) { return link(pawn, "LoopSounds", index, &slot_type); };
    const auto set_row = [&](int index, Name socket) {
        uint8_t* slot = row(index);
        const int32_t attachment_index = 0;
        std::memcpy(slot + sound_field->offset, &cue, sizeof cue);
        std::memcpy(slot + socket_field->offset, &socket, sizeof socket);
        std::memcpy(slot + index_field->offset, &attachment_index, sizeof attachment_index);
        bool_set(enable_field, slot + enable_field->offset, false);
    };
    const auto cached = [&](int index) {
        Object* component = nullptr;
        std::memcpy(&component, row(index) + cache_field->offset, sizeof component);
        return component;
    };

    set_row(0, names().make("LockSocket"));
    set_row(1, names().make("LockSocket"));
    set_row(2, Name{});
    set_meshes(live_mesh, drop);
    CHECK(npc_toggle_loop_sound(world, nullptr, 0, true, 0.1f));
    CHECK(npc_toggle_loop_sound(world, world.world_info(), 0, true, 0.1f));
    CHECK(npc_toggle_loop_sound(world, pawn, -1, true, 0.1f));
    CHECK(npc_toggle_loop_sound(world, pawn, 3, true, 0.1f));
    CHECK(npc_toggle_loop_sound(world, pawn, 0, false, 0.1f));
    CHECK(calls.empty());

    CHECK(npc_toggle_loop_sound(world, pawn, 0, true, 0.1f));
    Object* first = cached(0);
    CHECK(first && first->outer == pawn);
    CHECK_EQ(calls.size(), 3u);
    if (!first || calls.size() != 3) return;
    CHECK(calls[0].operation == Call::AttachSocket && calls[0].receiver == live_mesh);
    CHECK(calls[1].operation == Call::Stop && calls[1].receiver == first && !calls[1].cue_at_call);
    CHECK(calls[2].operation == Call::FadeIn && calls[2].receiver == first && calls[2].cue_at_call == cue);
    CHECK_EQ(calls[2].duration, 0.1f);
    CHECK_EQ(calls[2].volume, 1.f);
    CHECK(!bool_get(enable_field, row(0) + enable_field->offset));

    calls.clear();
    set_meshes(nullptr, drop);
    std::memcpy(row(0) + sound_field->offset, &replacement, sizeof replacement);
    CHECK(npc_toggle_loop_sound(world, pawn, 0, true, 0.2f));
    CHECK(cached(0) == first);
    CHECK_EQ(calls.size(), 2u);
    if (calls.size() != 2) return;
    CHECK(calls[0].operation == Call::Stop && calls[0].receiver == first && calls[0].cue_at_call == cue);
    CHECK(calls[1].operation == Call::FadeIn && calls[1].receiver == first &&
          calls[1].cue_at_call == replacement);
    CHECK_EQ(calls[1].duration, 0.2f);
    CHECK_EQ(calls[1].volume, 1.f);

    calls.clear();
    CHECK(npc_toggle_loop_sound(world, pawn, 1, true, 0.1f));
    Object* second = cached(1);
    CHECK(second);
    CHECK_EQ(calls.size(), 3u);
    if (!second || calls.size() != 3) return;
    CHECK(calls[0].operation == Call::AttachSocket && calls[0].receiver == drop_mesh);

    calls.clear();
    set_meshes(nullptr, nullptr);
    put(pawn, "Mesh", live_mesh);
    CHECK(npc_toggle_loop_sound(world, pawn, 0, true, 0.1f));
    CHECK(npc_toggle_loop_sound(world, pawn, 2, true, 0.1f));
    CHECK(cached(0) == first && !cached(2));
    CHECK(calls.empty());
    Object* empty = nullptr;
    std::memcpy(row(1) + sound_field->offset, &empty, sizeof empty);
    CHECK(npc_toggle_loop_sound(world, pawn, 1, false, 0.3f));
    CHECK_EQ(calls.size(), 1u);
    if (calls.size() != 1) return;
    CHECK(calls[0].operation == Call::FadeOut && calls[0].receiver == second);
    CHECK_EQ(calls[0].duration, 0.3f);
    CHECK_EQ(calls[0].volume, 0.f);
    CHECK(cached(1) == second);
    CHECK(world.get_object(second, "SoundCue") == cue);

    calls.clear();
    set_meshes(live_mesh, nullptr);
    CHECK(npc_toggle_loop_sound(world, pawn, 2, true, 0.1f));
    Object* third = cached(2);
    CHECK(third);
    CHECK_EQ(calls.size(), 3u);
    if (!third || calls.size() != 3) return;
    CHECK(calls[0].operation == Call::AttachActor && calls[0].receiver == pawn);
    std::memcpy(row(1) + cache_field->offset, &empty, sizeof empty);
    calls.clear();
    CHECK(world.event(pawn, "Destroyed"));
    CHECK(!cached(0) && !cached(1) && !cached(2));
    CHECK_EQ(calls.size(), 4u);
    if (calls.size() != 4) return;
    CHECK(calls[0].operation == Call::Stop && calls[0].receiver == first);
    CHECK(calls[1].operation == Call::Detach && calls[1].component == first);
    CHECK(calls[2].operation == Call::Stop && calls[2].receiver == third);
    CHECK(calls[3].operation == Call::Detach && calls[3].component == third);
}

TEST(w1_tv0033_loop_sound_empty_requests_advance_the_graph) {
    using namespace amr::sphinx;
    using namespace amr::sphinx::test;
    Fixture* f = ready();
    if (!f) return;
    Object* pawn = f->make("AliceGame.AliceGameBolterflyPawn", nullptr, "EmptyLoopSounds");
    CHECK(pawn);
    if (!pawn) return;

    struct Receiver : QueryPort {
        World& world;
        Object* pawn;
        int32_t sound;
        unsigned calls = 0;
        Receiver(World& w, Object* p, int32_t id) : world(w), pawn(p), sound(id) {}
        bool action(Handle, const Image&, const Action& action) override {
            CHECK(action.opcode == Opcode::ToggleLoopSound);
            ++calls;
            return npc_toggle_loop_sound(world, pawn, sound, true, 0.1f);
        }
    };
    for (const uint32_t slot : {2u, 4u}) {
        Image::Tables tables;
        tables.waits = {1.f};
        std::vector<Action> actions(slot, op(Opcode::RandomJump));
        actions.push_back(op(Opcode::ToggleLoopSound));
        actions.push_back(op(Opcode::WaitTime, 0));
        auto image = tape(std::move(actions), std::move(tables));
        auto brain = Brain::create(image, 0, owner);
        CHECK(brain && brain->start(0));
        if (!brain) continue;
        Receiver receiver(*f->world, slot == 2 ? nullptr : pawn, slot == 2 ? 0 : -1);
        Ports ports{receiver, nullptr, nullptr};
        CHECK(brain->step(0.f, {}, ports) == Status::Blocked);
        CHECK_EQ(receiver.calls, 1u);
        CHECK_EQ(brain->location().cursor, slot + 2);
    }
}

TEST(w1_tv0031_exit_receiver_disables_streaming_volume_and_unloads_npcs) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) return;
    const std::string level_name = "Chapter1_W1_P";
    const std::string npcs = "Chapter1_W1_VoT_05_NPC";
    std::string error;
    auto package = Package::load_file(std::string(dir) + "/" + level_name + ".upk", &error);
    CHECK(package);
    if (!package) return;
    auto npc_package = Package::load_file(std::string(dir) + "/" + npcs + ".upk", &error);
    CHECK(npc_package);
    if (!npc_package) return;
    Package* cooked = package.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(package), std::move(npc_package)));
    if (!fixture.ok) return;
    fixture.world.reset();
    fixture.world = std::make_unique<World>(fixture.lk, *fixture.vm);
    World& world = *fixture.world;
    world.register_natives();
    register_engine_actor_natives(*fixture.vm, world);
    CHECK(world.adopt_levels({level_name, npcs}, &error));
    auto* volume = fixture.lk.resolve(cooked, 268);
    auto* receiver = fixture.lk.resolve(cooked, 586);
    auto* unload = fixture.lk.resolve(cooked, 511);
    auto* checkpoint = fixture.lk.resolve(cooked, 485);
    CHECK(volume && receiver && unload && checkpoint);
    if (!volume || !receiver || !unload || !checkpoint) return;

    auto streaming = register_streaming(*fixture.vm, world, {}, false);
    streaming->set_stock_kismet_actions(true);
    CHECK(streaming->initialize({npcs}, &error));
    CHECK(streaming->level_loaded(npcs));
    Kismet k(fixture.lk, *fixture.vm, world);
    CHECK(k.initialize({level_name}, &error));
    CHECK(k.activate_event(receiver, nullptr, nullptr));
    for (int i = 0; i < 10; ++i) {
        k.tick(1.f / 30.f);
        if (!streaming->state().wants_loaded(npcs)) break;
    }
    CHECK(world.get_bool(volume, "bDisabled"));
    CHECK(get<int32_t>(unload, "ActivateCount") > 0);
    CHECK(!streaming->state().wants_loaded(npcs));
    CHECK(streaming->level_loaded(npcs));

    streaming->tick(1);
    CHECK(!streaming->level_loaded(npcs));
    for (int i = 0; i < 10; ++i) k.tick(1.f / 30.f);
    CHECK(get<int32_t>(checkpoint, "ActivateCount") > 0);
}

TEST(w1_collision_queries_ignore_deleted_geometry_owners) {
    auto* f = ready();
    if (!f) return;
    auto* owner = f->make("Engine.Actor", nullptr, "DeletedGeometryOwner");
    auto* component = f->make("Engine.BrushComponent", owner, "DeletedGeometryBrush");
    CHECK(owner && component);
    if (!owner || !component) return;
    put_bool(owner, "bCollideActors", true);
    put_bool(owner, "bBlockActors", true);
    put_bool(component, "CollideActors", true);
    put_bool(component, "BlockActors", true);
    put_bool(component, "BlockZeroExtent", true);
    put_bool(component, "BlockNonZeroExtent", true);
    CollisionGeometry geometry;
    geometry.add_box({}, {10, 10, 10}, owner, component, CollisionSource::Brush);
    geometry.finalize();
    const auto trace = [&](const Object* only) {
        return geometry.line_trace({-20, 0, 0}, {20, 0, 0}, {}, only).hit;
    };
    CHECK(trace(nullptr));
    CHECK(trace(component));
    CHECK(geometry.point_check({10, 0, 0}, {1, 1, 1}));
    put_bool(owner, "bDeleteMe", true);
    CHECK(!trace(nullptr));
    CHECK(!trace(component));
    CHECK(!geometry.point_check({10, 0, 0}, {1, 1, 1}));
}

TEST(w1_tv0031_exit_touch_enables_the_live_brush_for_extent_only) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) return;
    const std::string level_name = "Chapter1_W1_VoT_05_S";
    std::string error;
    auto package = Package::load_file(std::string(dir) + "/" + level_name + ".upk", &error);
    CHECK(package);
    if (!package) return;
    Package* cooked = package.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(package)));
    if (!fixture.ok) return;
    World& world = *fixture.world;
    Object* volume = fixture.lk.resolve(cooked, 38);
    Object* brush = fixture.lk.resolve(cooked, 7);
    Object* trigger = fixture.lk.resolve(cooked, 811);
    Object* touch = fixture.lk.resolve(cooked, 698);
    Object* first_gate = fixture.lk.resolve(cooked, 39);
    CHECK(volume && brush && trigger && touch && first_gate);
    if (!volume || !brush || !trigger || !touch || !first_gate) return;

    CHECK(get<Object*>(volume, "BrushComponent") == brush);
    CHECK(!world.get_bool(volume, "bCollideActors"));
    CHECK(!world.get_bool(brush, "CollideActors"));
    // PostBeginPlay enables this actor from bEnabled but retains the brush flags.
    CHECK(world.event(volume, "PostBeginPlay"));
    CHECK(world.get_bool(volume, "bCollideActors"));
    CHECK(!world.get_bool(brush, "CollideActors"));

    CollisionGeometry collision;
    collision.bind_moving_brushes(fixture.lk, level_name);
    CollisionGeometry uncooked;
    CHECK(uncooked.build_level(fixture.lk, level_name, &error));
    const Vec3 start{-147762.453f, -90737.492f, -130570.219f};
    const Vec3 end{start.x - 35.f, start.y - 27.f, start.z};
    const Vec3 extent{24.042f, 24.042f, 79.f};
    const auto hit = [&](Vec3 from, Vec3 to, Vec3 size, const CollisionGeometry* geometry = nullptr) {
        LineTraceQuery query;
        query.context = volume;
        query.accept = [](const void* selected, Object* actor, Object*, CollisionSource) {
            return selected == actor;
        };
        return (geometry ? *geometry : collision).line_trace(from, to, size, nullptr, -2.f, true,
                                    SweepContact::Any, nullptr, &query);
    };
    CHECK(!hit(start, end, extent).hit);
    CHECK(!hit(start, end, extent, &uncooked).hit);

    // TV-0031, different-blocker-after-exit-touch: drive the real touch output.
    Kismet k(fixture.lk, *fixture.vm, world);
    CHECK(k.adopt_sequence(touch->outer, nullptr));
    auto* player = fixture.make("AliceGame.AlicePawn", nullptr, "ExitPlayer");
    CHECK(player);
    if (!player) return;
    CHECK(k.activate_event(touch, trigger, player));
    for (int i = 0; i < 4; ++i) k.tick(1.f / 30.f);
    CHECK_EQ(world.get_byte(volume, "CollisionType"), 6);
    CHECK(world.get_bool(brush, "CollideActors"));
    CHECK(world.get_bool(brush, "BlockNonZeroExtent"));
    CHECK(!world.get_bool(brush, "BlockZeroExtent"));
    CHECK_EQ(world.get_byte(first_gate, "CollisionType"), 0);
    CHECK(hit(start, end, extent).component == brush);
    CHECK(hit(start, end, extent, &uncooked).component == brush);
    CHECK(!hit(start, end, {}).hit);

    // The collider follows the actor. A later trace at the cached position
    // sees only the static level, while the component can block at its new pose.
    Vec3 moved = world.get_vec(volume, "Location");
    moved.z += 5000.f;
    world.set_vec(volume, "Location", moved);
    CHECK(!hit(start, end, extent).hit);
    CHECK(!hit(start, end, extent, &uncooked).hit);
    CHECK(hit({start.x, start.y, start.z + 5000.f}, {end.x, end.y, end.z + 5000.f},
              extent, &uncooked).component == brush);
    CHECK(hit({start.x, start.y, start.z + 5000.f},
              {end.x, end.y, end.z + 5000.f}, extent).component == brush);
    world.set_bool(volume, "bBlockActors", false);
    CHECK(!hit({start.x, start.y, start.z + 5000.f},
               {end.x, end.y, end.z + 5000.f}, extent).hit);

    // Equal hits choose the first export even when linker slots are reversed.
    auto* second_brush = get<Object*>(first_gate, "BrushComponent");
    CHECK(second_brush);
    if (!second_brush) return;
    put_bool(first_gate, "bStatic", false);
    put(second_brush, "Brush", get<Object*>(brush, "Brush"));
    world.set_vec(first_gate, "Location", moved);
    world.set_rot(first_gate, "Rotation", world.get_rot(volume, "Rotation"));
    world.set_float(first_gate, "DrawScale", world.get_float(volume, "DrawScale"));
    world.set_vec(first_gate, "DrawScale3D", world.get_vec(volume, "DrawScale3D"));
    for (auto* gate : {volume, first_gate}) {
        put_bool(gate, "bCollideActors", true);
        put_bool(gate, "bBlockActors", true);
        auto* comp = get<Object*>(gate, "BrushComponent");
        put_bool(comp, "CollideActors", true);
        put_bool(comp, "BlockActors", true);
        put_bool(comp, "BlockNonZeroExtent", true);
    }
    // Streaming can reuse linker slots out of export order. Swap only the
    // iteration slots during binding, then restore ID lookups before tracing.
    auto& slots = const_cast<std::vector<Object*>&>(fixture.lk.objects());
    std::swap(slots[volume->id], slots[first_gate->id]);
    collision.bind_moving_brushes(fixture.lk, level_name);
    std::swap(slots[volume->id], slots[first_gate->id]);
    const Vec3 from{start.x, start.y, start.z + 5000.f};
    const Vec3 to{end.x, end.y, end.z + 5000.f};
    const auto tie = [&] {
        LineTraceQuery query;
        query.context = &level_name;
        query.accept = [](const void* selected, Object* actor, Object*, CollisionSource) {
            return actor && actor->package && actor->package->name() == *static_cast<const std::string*>(selected);
        };
        return collision.line_trace(from, to, extent, nullptr, -2.f, true,
                                    SweepContact::Any, nullptr, &query);
    };
    CHECK(tie().actor == volume);

    // Remove still-live objects to model unload before their storage is freed.
    collision.remove_objects({brush});
    CHECK(!hit(from, to, extent).hit);
    CHECK(tie().actor == first_gate);
    collision.remove_objects({first_gate});
    CHECK(!tie().hit);
}

TEST(w1_decal_reset_detaches_and_restores_the_component_archetype) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    auto* owner = f->make("Engine.Actor", nullptr, "DecalOwner");
    auto* model = f->make("Engine.DecalComponent", owner, "DecalTemplate");
    auto* decal = f->make("Engine.DecalComponent", owner, "PooledDecal");
    CHECK(owner && model && decal);
    if (!owner || !model || !decal) return;

    model->flags |= RF_ArchetypeObject;
    decal->archetype = model;
    world.set_float(model, "Width", 24.f);
    world.set_float(model, "Height", 48.f);
    world.set_float(decal, "Width", 77.f);
    world.set_float(decal, "Height", 91.f);
    world.set_object(decal, "Owner", owner);
    world.set_bool(decal, "bAttached", true);
    add_object(owner, "Components", decal);
    add_object(owner, "AllComponents", decal);

    CHECK(call(world, decal, "ResetToDefaults", {}));
    CHECK_EQ(world.get_float(decal, "Width"), 24.f);
    CHECK_EQ(world.get_float(decal, "Height"), 48.f);
    CHECK(!world.get_bool(decal, "bAttached"));
    CHECK(!world.get_object(decal, "Owner"));
    CHECK_EQ(get<ScriptArray>(owner, "Components").num, 0);
    CHECK_EQ(get<ScriptArray>(owner, "AllComponents").num, 0);

    auto* child = f->make("Engine.DecalComponent", model, "DecalTemplateChild");
    CHECK(child);
    if (!child) return;
    world.set_float(child, "Width", 12.f);
    CHECK(call(world, child, "ResetToDefaults", {}));
    CHECK_EQ(world.get_float(child, "Width"), 12.f);
}

TEST(w1_pawn_landing_notifies_controller_and_pawn_before_walking) {
    if (skip_if_no_data()) return;
    Fixture fixture;
    CHECK(fixture.load());
    if (!fixture.ok) return;
    auto& world = *fixture.world;
    auto* pawn = fixture.make("AliceGame.AlicePawn", nullptr, "LandingOrderPawn");
    auto* controller = fixture.make("AliceGame.AlicePlayerController", nullptr, "LandingOrderController");
    auto* floor = fixture.make("Engine.Actor", nullptr, "LandingOrderFloor");
    CHECK(pawn && controller && floor);
    if (!pawn || !controller || !floor) return;
    world.set_object(controller, "Pawn", pawn);
    world.set_object(pawn, "Controller", controller);
    world.set_bool(controller, "bNotifyPostLanded", true);
    world.set_bool(floor, "bCollideActors", true);

    static std::vector<std::string> events;
    static Object* expected_floor = nullptr;
    expected_floor = floor;
    auto install = [&](const char* path, NativeFn handler) {
        auto* fn = static_cast<Function*>(fixture.lk.find(path, "Function"));
        CHECK(fn && fixture.vm->register_native(path, handler));
        if (fn) {
            fn->func_flags |= FUNC_Native;
            fn->script.clear();
        }
    };
    install("Engine.PlayerController.NotifyLanded", [](Vm& vm, Frame& frame, Object* receiver, uint8_t* result) {
        Vec3 normal;
        vm.get_struct(frame, &normal, sizeof normal);
        CHECK(vm.get_object(frame) == expected_floor);
        CHECK_EQ(normal.z, 1.f);
        vm.finish(frame);
        auto* pawn = vm.world->get_object(receiver, "Pawn");
        CHECK_EQ(vm.world->get_byte(pawn, "Physics"), PHYS_Falling);
        CHECK(vm.world->get_vec(pawn, "Velocity").z < 0.f);
        events.emplace_back("controller");
        const uint32_t handled = vm.world->get_bool(receiver, "bUpdating");
        if (handled) vm.world->set_byte(pawn, "Physics", PHYS_Swimming);
        if (result) std::memcpy(result, &handled, sizeof handled);
    });
    install("AliceGame.AlicePawn.Landed", [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
        Vec3 normal;
        vm.get_struct(frame, &normal, sizeof normal);
        CHECK(vm.get_object(frame) == expected_floor);
        vm.finish(frame);
        CHECK_EQ(vm.world->get_byte(receiver, "Physics"), PHYS_Falling);
        CHECK_EQ(vm.world->get_vec(receiver, "Floor").z, normal.z);
        CHECK(vm.world->get_vec(receiver, "Velocity").z < 0.f);
        events.emplace_back("pawn");
    });
    install("Engine.Controller.NotifyPostLanded", [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
        vm.finish(frame);
        auto* pawn = vm.world->get_object(receiver, "Pawn");
        const uint8_t expected = vm.world->get_bool(receiver, "bUpdating") ? PHYS_Swimming : PHYS_Walking;
        CHECK_EQ(vm.world->get_byte(pawn, "Physics"), expected);
        events.emplace_back("post");
    });

    GeometryCollisionWorld geometry;
    geometry.geometry.add_box({0, 0, -10}, {100, 100, 10}, floor);
    geometry.geometry.finalize();
    auto* previous = collision_world();
    set_collision_world(&geometry);
    world.set_vec(pawn, "Location", {0.f, 0.f, 110.f});
    CHECK(place_pawn_on_floor(world, pawn));
    const auto floor_location = world.get_vec(pawn, "Location");
    for (const bool handled : {false, true}) {
        events.clear();
        world.set_bool(controller, "bUpdating", handled);
        world.set_vec(pawn, "Location", floor_location);
        world.set_vec(pawn, "Velocity", {0.f, 0.f, -300.f});
        world.set_byte(pawn, "Physics", PHYS_Falling);
        world.set_byte(pawn, "SpecialMove", 4);
        tick_pawn(world, pawn, 1.f / 30.f);
        if (handled) CHECK((events == std::vector<std::string>{"controller", "post"}));
        else CHECK((events == std::vector<std::string>{"controller", "pawn", "post"}));
        const uint8_t expected = handled ? PHYS_Swimming : PHYS_Walking;
        CHECK_EQ(world.get_byte(pawn, "Physics"), expected);
    }
    set_collision_world(previous);
    forget_pawn_movement(pawn);
    expected_floor = nullptr;
}

TEST(w1_jump_rise_applies_launch_velocity_before_falling_physics) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "JumpRisePawn");
    CHECK(pawn);
    if (!pawn) return;

    GeometryCollisionWorld floor;
    floor.geometry.add_box({0, 0, -10}, {100, 100, 10});
    floor.geometry.finalize();
    auto* previous = collision_world();
    set_collision_world(&floor);
    world.set_vec(pawn, "Location", {0, 0, 100});
    CHECK(place_pawn_on_floor(world, pawn));
    const auto start = world.get_vec(pawn, "Location");
    const auto landings = pawn_movement_info(pawn).landings;

    // The properties at the end of the cooked DoJump call, before PlayRise.
    world.set_byte(pawn, "Physics", PHYS_Falling);
    world.set_byte(pawn, "SpecialMove", 3);
    world.set_byte(pawn, "CurrentJumpStatus", 1);
    world.set_vec(pawn, "PendingVelocity", {0, 0, 839.643f});
    world.set_vec(pawn, "Velocity", {});
    CHECK_EQ(tick_pawn(world, pawn, 1.f / 30), 0.f);
    CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Falling);
    CHECK_EQ(world.get_vec(pawn, "Location").z, start.z);
    CHECK_EQ(world.get_vec(pawn, "Velocity").z, 0.f);
    CHECK_EQ(pawn_movement_info(pawn).landings, landings);

    // PlayRise copies the pending velocity and advances EMT_Jump to EMT_Rise.
    world.set_vec(pawn, "Velocity", world.get_vec(pawn, "PendingVelocity"));
    world.set_byte(pawn, "CurrentJumpStatus", 2);
    CHECK(tick_pawn(world, pawn, 1.f / 30) > 0.f);
    CHECK(world.get_vec(pawn, "Location").z > start.z);
    CHECK(world.get_vec(pawn, "Velocity").z > 0.f);
    CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Falling);
    CHECK_EQ(pawn_movement_info(pawn).landings, landings);

    // A previous jump's PendingVelocity can still be set during an ordinary fall.
    world.set_byte(pawn, "SpecialMove", 0);
    world.set_vec(pawn, "Location", start);
    world.set_vec(pawn, "Velocity", {});
    tick_pawn(world, pawn, 1.f / 30);
    CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Walking);
    CHECK_EQ(pawn_movement_info(pawn).landings, landings + 1);
    set_collision_world(previous);
}

TEST(w1_vot05_exit_simple_box_avoids_the_tree_kdop_contact) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) {
        amrtest::skip("VoT_05 level package directory is not configured");
        return;
    }
    const std::string level_name = "Chapter1_W1_VoT_05";
    std::string error;
    auto level = Package::load_file(std::string(dir) + "/" + level_name + ".upk", &error);
    CHECK(level);
    if (!level) return;
    Package* cooked = level.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(level)));
    if (!fixture.ok) return;
    Object* tree = fixture.lk.resolve(cooked, 1619);
    CHECK(tree);
    if (!tree) return;

    // Replay contact at f3711. This is a geometry query at the recorded
    // transform. The scene and its collision flags come from the cooked asset.
    const Vec3 start{-147916.500f, -89842.742f, -131055.609f};
    const Vec3 end{start.x, start.y - 19.5f, start.z};
    const float xy_extent = 34.f * 0.70710678f;
    const Vec3 extent{xy_extent, xy_extent, 79.f};
    const bool saved_mode = cooked_collision_flags();
    for (bool use_cooked_flags : {false, true}) {
        set_cooked_collision_flags(use_cooked_flags);
        CollisionGeometry geometry;
        const bool built = geometry.build(fixture.lk, {level_name}, &error);
        CHECK(built);
        if (!built) continue;
        const auto hit = geometry.line_trace(start, end, extent, tree, -2.f, true);
        CHECK_EQ(hit.hit, !use_cooked_flags);
        if (!use_cooked_flags && hit.hit) {
            CHECK(hit.source == CollisionSource::StaticMesh);
            CHECK_EQ(hit.time, 0.f);
        }
    }
    set_cooked_collision_flags(true);
    char path[] = "/tmp/amr-w1-tree-alc3-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        close(fd);
        LevelCollisionIdentity identity;
        const bool identified = level_collision_identity(fixture.lk, level_name, "", &identity, &error, nullptr, 3);
        CollisionGeometry packer;
        CollisionGeometry packed;
        const bool loaded = identified &&
            packer.cook_level_instanced(path, fixture.lk, level_name, identity.key, identity.sources, &error) &&
            packed.load_level_cooked(path, fixture.lk, identity.key, identity.sources, &error, 3);
        if (!loaded) std::puts(error.c_str());
        CHECK(loaded);
        if (loaded) {
            CHECK(packed.is_instanced());
            CHECK(!packed.line_trace(start, end, extent, tree, -2.f, true).hit);
            LineTraceQuery query;
            query.complex = true;
            const auto complex = packed.line_trace(start, end, extent, tree, -2.f, true,
                                                   SweepContact::Any, nullptr, &query);
            CHECK(complex.hit);
            CHECK(complex.source == CollisionSource::StaticMesh);
            CHECK_EQ(complex.time, 0.f);
        }
        std::remove(path);
    }
    set_cooked_collision_flags(saved_mode);
}

TEST(w1_vot06_exclusion_brush_supports_npcs_but_not_the_player) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) {
        amrtest::skip("VoT_06_NPC level package directory is not configured");
        return;
    }
    const std::string level_name = "Chapter1_W1_VoT_06_NPC";
    std::string error;
    auto level = Package::load_file(std::string(dir) + "/" + level_name + ".upk", &error);
    CHECK(level);
    if (!level) return;
    Package* cooked = level.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(level)));
    if (!fixture.ok) return;
    auto& world = *fixture.world;
    auto* volume = fixture.lk.resolve(cooked, 707);
    auto* brush = get<Object*>(volume, "BrushComponent");
    auto* pawn = fixture.make("AliceGame.AlicePawn", nullptr, "ExclusionVolumePlayer");
    auto* npc = fixture.make("AliceGame.AliceGameBolterflyPawn", nullptr, "ExclusionVolumeNPC");
    auto* controller = fixture.make("AliceGame.AlicePlayerController", nullptr, "ExclusionVolumeController");
    CHECK(volume && brush && pawn && npc && controller);
    if (!volume || !brush || !pawn || !npc || !controller) return;
    CHECK(get_bool(volume, "bBlockNPCOnly"));
    CHECK(get_bool(volume, "bBlockActors"));
    CHECK(get_bool(volume, "bCollideActors"));
    CHECK(get_bool(brush, "BlockNonZeroExtent"));
    world.set_object(pawn, "Controller", controller);
    world.set_bool(controller, "bIsPlayer", true);

    GeometryCollisionWorld collision;
    const bool built = collision.geometry.build(fixture.lk, {level_name}, &error);
    if (!built) std::puts(error.c_str());
    CHECK(built);
    if (!built) return;
    const Vec3 from{-146272.328f, -99867.4766f, -130180.f};
    const Vec3 to{from.x, from.y, from.z - 140.f};
    const Vec3 extent{24.f, 24.f, 79.f};
    const auto hit = [&](const Object* source, uint32_t flags, const Object* component = nullptr) {
        const auto filter = blocking_volume_trace_filter(source, flags);
        LineTraceQuery query;
        query.filter = filter ? &filter : nullptr;
        return collision.geometry.line_trace(from, to, extent, component, 0.7f, true,
                                             SweepContact::Blocking, nullptr, &query);
    };
    constexpr uint32_t ordinary = 0x000020DF;
    CHECK(hit(npc, ordinary).actor == volume);
    CHECK(hit(pawn, ordinary).actor != volume);
    CHECK(hit(nullptr, ordinary).actor != volume);
    CHECK(hit(nullptr, kTraceIncludeKynapseExclusion).actor == volume);
    CHECK(hit(pawn, kTraceIncludeKynapseExclusion).actor == volume);
    CHECK(hit(pawn, ordinary, brush).actor == volume);
    CHECK_NEAR(hit(npc, ordinary).location.z, -130193.f, 0.02f);

    auto* previous = collision_world();
    set_collision_world(&collision);
    world.set_vec(pawn, "Location", from);
    const bool found_floor = place_pawn_on_floor(world, pawn);
    CHECK(!found_floor || world.get_object(pawn, "Base") != volume);
    set_collision_world(previous);

    world.set_bool(volume, "bBlockNPCOnly", false);
    CHECK(hit(pawn, ordinary).actor != volume);
    CHECK(hit(npc, ordinary).actor != volume);
    CHECK(hit(nullptr, kTraceIncludeKynapseExclusion).actor == volume);
    world.set_bool(volume, "bBlockNPCOnly", true);
    world.set_bool(controller, "bIsPlayer", false);
    CHECK(hit(pawn, ordinary).actor == volume);
}

TEST(w1_tv0031_desired_volume_filter_is_pawn_local_and_reversible) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    auto* fly = f->make("AliceGame.AliceGameBolterflyPawn", nullptr, "DesiredVolumeFly");
    auto* other = f->make("AliceGame.AlicePawn", nullptr, "DesiredVolumeAlice");
    auto* desired = f->make("Engine.BlockingVolume", nullptr, "DesiredVolume");
    auto* regular = f->make("Engine.BlockingVolume", nullptr, "RegularVolume");
    CHECK(fly && other && desired && regular);
    if (!fly || !other || !desired || !regular) return;

    put_bool(desired, "bBlockingDesiredNPC", true);
    put_bool(regular, "bBlockingDesiredNPC", false);
    for (auto* volume : {desired, regular}) {
        put_bool(volume, "bCollideActors", true);
        put_bool(volume, "bBlockActors", true);
    }
    world.set_byte(fly, "Physics", 4);
    GeometryCollisionWorld collision;
    collision.geometry.add_box({50, 0, 0}, {2, 20, 20}, desired);
    collision.geometry.add_box({90, 0, 0}, {2, 20, 20}, regular);
    collision.geometry.finalize();
    const auto hit = [&](const Object* source, Vec3 extent) {
        const auto filter = blocking_volume_trace_filter(source);
        LineTraceQuery query;
        query.filter = &filter;
        SweepHit result;
        CHECK(collision.line_trace({0, 0, 0}, {120, 0, 0}, extent, &result,
                                   nullptr, -2.f, true, SweepContact::Any, filter ? &query : nullptr));
        return result.actor;
    };
    CHECK(hit(fly, {}) == desired);
    for (int repeat = 0; repeat < 2; ++repeat) {
        npc_set_skip_desired_blocking(world, fly, true);
        CHECK(hit(fly, {}) == regular);
        CHECK(hit(fly, {4, 4, 8}) == regular);
        CHECK(hit(other, {}) == desired);
        CHECK_EQ(world.get_byte(fly, "Physics"), 4);
    }
    npc_set_skip_desired_blocking(world, other, true);
    npc_set_skip_desired_blocking(world, nullptr, true);
    CHECK(hit(other, {}) == desired);
    npc_set_skip_desired_blocking(world, fly, false);
    CHECK(hit(fly, {4, 4, 8}) == desired);
    CHECK(get_bool(desired, "bBlockingDesiredNPC"));
    CHECK(get_bool(desired, "bBlockActors"));
}

namespace {
struct PepperGrantCall {
    Object* weapon;
    int32_t level;
};
std::vector<PepperGrantCall> pepper_grant_calls;
void capture_pepper_grant(Vm& vm, Frame& frame, Object*, uint8_t*) {
    Object* weapon = vm.get_object(frame);
    const int32_t level = vm.get_int(frame);
    vm.finish(frame);
    pepper_grant_calls.push_back({weapon, level});
}
std::vector<uint8_t> pepper_ability_calls;
void capture_pepper_ability(Vm& vm, Frame& frame, Object*, uint8_t*) {
    pepper_ability_calls.push_back(vm.get_byte(frame));
    vm.finish(frame);
}
}  // namespace

TEST(w1_vot06_ability_actions_apply_the_cooked_pepper_grant_and_aiming) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) {
        amrtest::skip("VoT_06 level package directory is not configured");
        return;
    }

    auto level = Package::load_file(std::string(dir) + "/Chapter1_W1_VoT_06_S.upk", nullptr);
    CHECK(level);
    if (!level) return;
    Package* cooked = level.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(level)));
    if (!fixture.ok) return;
    World& world = *fixture.world;
    Vm& vm = *fixture.vm;
    auto* grant_op = fixture.lk.resolve(cooked, 1340);
    auto* aim_op = fixture.lk.resolve(cooked, 1339);
    auto* controller = fixture.make("AliceGame.AlicePlayerController", nullptr, "PepperController");
    auto* pawn = fixture.make("AliceGame.AlicePawn", nullptr, "PepperAlice");
    CHECK(grant_op && aim_op && controller && pawn);
    if (!grant_op || !aim_op || !controller || !pawn) return;
    LocalPlayer player(world, vm);
    std::string error;
    CHECK(player.create(controller, &error));
    if (world.local_player() != &player) {
        std::printf("    player initialization: %s\n", error.c_str());
        return;
    }
    CHECK_EQ(world.adopt_streamed_level(nullptr, {controller, pawn}), 2u);
    put(controller, "Pawn", pawn);
    put(controller, "MyAlicePawn", pawn);
    put(pawn, "Controller", controller);

    // Keep the real sequence links, local player variable, and cooked
    // AddPiperGrinder condition. Observe only the controller call boundary.
    auto* grant = vm.find_function(controller, names().make("AddNewAliceWeapon"));
    auto* ability = vm.find_function(controller, names().make("SetAbility"));
    auto* weapon_level = prop(controller, "WeaponLevel");
    CHECK(grant && ability && weapon_level && weapon_level->array_dim > 3);
    if (!grant || !ability || !weapon_level || weapon_level->array_dim <= 3) return;
    CHECK(vm.register_native(grant->path(), capture_pepper_grant));
    CHECK(vm.register_native(ability->path(), capture_pepper_ability));
    grant->func_flags |= FUNC_Native;
    ability->func_flags |= FUNC_Native;
    ability->script.clear(); // The test double reads the event parameter buffer.
    int32_t rank = 0;
    auto* rank_bytes = controller->props + weapon_level->offset + 3 * weapon_level->elem_size;
    std::memcpy(rank_bytes, &rank, sizeof rank);

    register_kismet_natives(vm, world, false);
    Kismet& k = *world.kismet();
    CHECK(k.adopt_sequence(grant_op->outer, nullptr));
    pepper_ability_calls.clear();
    pepper_grant_calls.clear();
    CHECK(k.activate_input(grant_op, 0));
    CHECK(output_impulse(grant_op, 0));
    CHECK_EQ(pepper_grant_calls.size(), 1u);
    if (!pepper_grant_calls.empty()) {
        CHECK(pepper_grant_calls.front().weapon == fixture.lk.find_class("AliceGame.EyeStaff"));
        CHECK_EQ(pepper_grant_calls.front().level, 1);
    }
    rank = 2;
    std::memcpy(rank_bytes, &rank, sizeof rank);
    CHECK(k.activate_input(grant_op, 0));
    CHECK_EQ(pepper_grant_calls.size(), 1u);
    put_bool(pawn, "bCanAiming", false);
    CHECK(k.activate_input(aim_op, 0));
    CHECK(world.get_bool(pawn, "bCanAiming"));
    CHECK(output_impulse(aim_op, 0));
    CHECK((pepper_ability_calls == std::vector<uint8_t>{15, 15, 10}));
    CHECK(world.event_errors().empty());

    // TV-0047: all four weapon helpers, the fourteen independent live
    // writes, Remove, and the callback/Out behavior with missing receivers.
    constexpr const char* permissions[] = {
        "bCanCombat", "bCanDoubleJump", "bCanFloat", "bCanShrink", "bCanClockBomb",
        "bCanHysteria", "bCanBlock", "bCanDeflect", "bCanDodge", "bCanEnableSonar",
        "bCanAiming", "bCanLockon", "bCanShowCat", "bCanShowPath",
    };
    for (uint8_t i = 0; i < std::size(permissions); ++i) {
        const auto* expected = permissions[i];
        put<uint8_t>(aim_op, "AbilityToControl", i);
        put_bool(pawn, expected, false);
        put_bool(pawn, "bArchetypeWonderLand", true);
        CHECK(k.activate_input(aim_op, 0));
        CHECK(output_impulse(aim_op, 0));
        CHECK(world.get_bool(pawn, expected));
        CHECK(world.get_bool(pawn, "bArchetypeWonderLand"));
        CHECK_EQ(pepper_ability_calls.back(), i);
        CHECK(k.activate_input(aim_op, 1));
        CHECK(!world.get_bool(pawn, expected));
        CHECK(world.get_bool(pawn, "bArchetypeWonderLand"));
    }

    constexpr const char* weapons[] = {"AliceGame.VorpalBlade", "AliceGame.EyeStaff",
                                      "AliceGame.HobbyHorse", "AliceGame.TeapotCannon"};
    constexpr unsigned slots[] = {0, 3, 1, 2};
    for (uint8_t i = 0; i < std::size(weapons); ++i) {
        put<uint8_t>(grant_op, "AbilityToControl", 14 + i);
        auto* slot = controller->props + weapon_level->offset + slots[i]*weapon_level->elem_size;
        rank = 0;
        std::memcpy(slot, &rank, sizeof rank);
        pepper_grant_calls.clear();
        CHECK(k.activate_input(grant_op, 0));
        CHECK_EQ(pepper_grant_calls.size(), 1u);
        if (!pepper_grant_calls.empty()) {
            CHECK(pepper_grant_calls.front().weapon == fixture.lk.find_class(weapons[i]));
            CHECK_EQ(pepper_grant_calls.front().level, 1);
        }
        CHECK(k.activate_input(grant_op, 1));
        CHECK_EQ(pepper_grant_calls.size(), 1u);
        rank = 2;
        std::memcpy(slot, &rank, sizeof rank);
        CHECK(k.activate_input(grant_op, 0));
        CHECK_EQ(pepper_grant_calls.size(), 1u);
    }

    put<uint8_t>(aim_op, "AbilityToControl", 3);
    put<Object*>(controller, "MyAlicePawn", nullptr);
    const auto recorded = pepper_ability_calls.size();
    CHECK(k.activate_input(aim_op, 0));
    CHECK(output_impulse(aim_op, 0));
    CHECK_EQ(pepper_ability_calls.size(), recorded + 1);
    CHECK(!world.get_bool(pawn, "bCanShrink"));
    world.set_local_player(nullptr);
    CHECK(k.activate_input(aim_op, 0));
    CHECK(output_impulse(aim_op, 0));
    CHECK_EQ(pepper_ability_calls.size(), recorded + 1);

}

TEST(w1_tv0031_cooked_grant_uses_controller_row_three_and_level_one) {
    Fixture* f = ready();
    if (!f) return;
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "PepperGrantController");
    auto* action = f->make("AliceGame.SeqAct_AliceAbilityControl", nullptr, "PepperGrantAction");
    CHECK(controller && action);
    if (!controller || !action) return;
    auto* level = prop(controller, "WeaponLevel");
    Function* grant = f->vm->find_function(controller, names().make("AddNewAliceWeapon"));
    CHECK(level && level->pk == PropKind::Int && level->array_dim > 3 && grant);
    if (!level || level->pk != PropKind::Int || level->array_dim <= 3 || !grant) return;
    const auto flags = grant->func_flags;
    const auto path = grant->path();
    CHECK(f->vm->register_native(path, capture_pepper_grant));
    grant->func_flags |= FUNC_Native;
    f->world->set_object(action, "APC", controller);
    const auto invoke = [&](int32_t row_three) {
        int32_t other_row = row_three == 0 ? 2 : 0;
        std::memcpy(controller->props + level->offset + 2 * level->elem_size, &other_row, sizeof other_row);
        std::memcpy(controller->props + level->offset + 3 * level->elem_size, &row_three, sizeof row_three);
        pepper_grant_calls.clear();
        CHECK(f->world->event(action, "AddPiperGrinder"));
    };
    invoke(0);
    CHECK_EQ(pepper_grant_calls.size(), 1u);
    if (!pepper_grant_calls.empty()) {
        CHECK(pepper_grant_calls.front().weapon == f->lk.find_class("AliceGame.EyeStaff"));
        CHECK_EQ(pepper_grant_calls.front().level, 1);
    }
    for (const int32_t rank : {2, -1}) {
        invoke(rank);
        CHECK(pepper_grant_calls.empty());
    }
    grant->func_flags = flags;
}

TEST(w1_reviewed_breakable_lighting_and_bounds) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* shell = f->make("AliceGame.GameBreakableActor", nullptr, "ParticleLightingShell");
    Class* emitter_class = f->lk.find_class("Engine.EmitterSpawnable");
    CHECK(shell && emitter_class);
    if (!shell || !emitter_class) return;
    Object* emitter = world.spawn(emitter_class, nullptr, {}, {}, {}, nullptr, nullptr);
    Object* component = emitter ? get<Object*>(emitter, "ParticleSystemComponent") : nullptr;
    CHECK(component);
    if (!component) return;

    auto* source = prop(shell, "ParticleLightingChannels");
    auto* destination = prop(component, "LightingChannels");
    const auto* type = source ? prop_struct_type(source) : nullptr;
    const auto* initialized = type ? type->find_prop(names().make("bInitialized")) : nullptr;
    const auto* static_channel = type ? type->find_prop(names().make("Static")) : nullptr;
    CHECK(source && destination && type && initialized && static_channel);
    if (!source || !destination || !type || !initialized || !static_channel) return;

    auto* from = shell->props + source->offset;
    auto* to = component->props + destination->offset;
    put_bool(shell, "bParticlesAcceptLights", true);
    put_bool(shell, "bParticlesAcceptDynamicLights", false);
    put_bool(component, "bAcceptsLights", false);
    put_bool(component, "bAcceptsDynamicLights", true);
    bool_set(initialized, from + initialized->offset, false);
    bool_set(static_channel, from + static_channel->offset, true);
    bool_set(static_channel, to + static_channel->offset, false);
    CHECK(call(world, shell, "SetParticlesLighting", {{arg_object(emitter)}}));
    CHECK(get_bool(component, "bAcceptsLights"));
    CHECK(!get_bool(component, "bAcceptsDynamicLights"));
    CHECK(bool_get(initialized, from + initialized->offset));
    CHECK(bool_get(initialized, to + initialized->offset));
    CHECK(bool_get(static_channel, to + static_channel->offset));
    world.destroy(emitter);
}

TEST(w1_tv0035_breakable_target_location_uses_live_render_bounds) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* shell = f->make("AliceGame.GameBreakableActor", nullptr, "TargetBoundsShell");
    auto* render = f->make("Engine.DrawSphereComponent", shell, "TargetBoundsRender");
    CHECK(shell && render);
    if (!shell || !render) return;

    const Vec3 position{-152627.59375f, -101765.2265625f, -131295.546875f};
    const Vec3 center{-152625, -101760, -131280};
    world.set_vec(shell, "Location", position);
    world.set_vec(shell, "DrawScale3D", {1, 1, 1});
    world.set_float(shell, "DrawScale", 1.f);
    const auto query = [&](bool request_alternate, Vec3 expected) {
        Vec3 result{};
        CHECK(world.event_parms(shell, "GetTargetLocation", [&](Function* fn, uint8_t* parms) {
            for (const Property* p : fn->own_props)
                if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) &&
                    p->pk == PropKind::Bool) bool_set(p, parms + p->offset, request_alternate);
        }, [&](Function* fn, const uint8_t* parms) {
            if (const auto* p = fn->return_prop) std::memcpy(&result, parms + p->offset, sizeof result);
        }));
        CHECK_NEAR(result.x, expected.x, 1e-5f);
        CHECK_NEAR(result.y, expected.y, 1e-5f);
        CHECK_NEAR(result.z, expected.z, 1e-5f);
    };
    put(shell, "RenderComponent", static_cast<Object*>(nullptr));
    query(true, position);
    put(shell, "RenderComponent", render);
    world.set_vec(render, "Translation", {center.x - position.x, center.y - position.y, center.z - position.z});
    query(false, center);
    const Vec3 published{15, 20, 25};
    put_struct_member(render, "Bounds", "Origin", &published, sizeof published);
    query(false, published);
    const Vec3 zero{};
    const Vec3 extent{8, 8, 8};
    put_struct_member(render, "Bounds", "Origin", &zero, sizeof zero);
    put_struct_member(render, "Bounds", "BoxExtent", &extent, sizeof extent);
    query(false, zero);
    put_struct_member(render, "Bounds", "BoxExtent", &zero, sizeof zero);
    world.set_rot(shell, "Rotation", {0, 16384, 0});
    world.set_float(shell, "DrawScale", 2.f);
    world.set_vec(shell, "PrePivot", {90, 40, 30});
    world.set_vec(render, "Translation", {10, 0, 0});
    put_bool(render, "AbsoluteTranslation", true);
    query(false, {0, 20, 0});
    put_bool(render, "AbsoluteRotation", true);
    put_bool(render, "AbsoluteScale", true);
    query(false, {10, 0, 0});
    const std::vector<uint8_t> before(shell->props, shell->props + shell->cls->props_size);
    CHECK(world.event_parms(shell, "RemoveDecals", {}));
    CHECK(std::memcmp(before.data(), shell->props, before.size()) == 0);
}

TEST(w1_tv0035_cooked_breakable_threshold_is_strict_and_carries_over) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* shell = f->make("AliceGame.GameBreakableActor", nullptr, "ThresholdShell");
    auto* damage_type = f->lk.find_class("Engine.DamageType");
    CHECK(shell && damage_type);
    if (!shell || !damage_type) return;

    auto* steps = prop(shell, "BreakableSteps");
    CHECK(steps);
    if (!steps) return;
    const Struct* type = nullptr;
    auto* row = grow_row(shell->props, steps, 1, &type);
    CHECK(row && type);
    if (!row || !type) return;
    const auto* threshold = type->find_prop(names().make("DamageThreshold"));
    CHECK(threshold);
    if (!threshold) return;

    const auto step = [&](int32_t index) {
        return grow_row(shell->props, steps, index, &type) + threshold->offset;
    };
    float start = 10.f;
    std::memcpy(step(0), &start, sizeof start);
    std::memcpy(step(1), &start, sizeof start);
    put(shell, "CurrentBreakableStep", int32_t(0));
    put_bool(shell, "bHidden", false);
    const auto hit = [&](int32_t packet) {
        return world.event_parms(shell, "TakeDamage", [&](Function* fn, uint8_t* parms) {
            if (const auto* p = fn->find_prop(names().make("Damage")))
                std::memcpy(parms + p->offset, &packet, sizeof packet);
            if (const auto* p = fn->find_prop(names().make("DamageType")))
                std::memcpy(parms + p->offset, &damage_type, sizeof damage_type);
        });
    };
    const auto remaining = [&](int32_t index) {
        float value = 0.f;
        std::memcpy(&value, step(index), sizeof value);
        return value;
    };
    CHECK(hit(0));
    CHECK_EQ(remaining(0), 10.f);
    CHECK(hit(2));
    CHECK_EQ(remaining(0), 8.f);
    CHECK_EQ(remaining(1), 10.f);
    for (int i = 0; i < 4; ++i) CHECK(hit(2));
    CHECK_EQ(remaining(0), 0.f);
    CHECK_EQ(get<int32_t>(shell, "CurrentBreakableStep"), 0);
    CHECK(hit(2));
    CHECK_EQ(get<int32_t>(shell, "CurrentBreakableStep"), 1);
    CHECK_EQ(remaining(1), 8.f);

    auto* player = f->make("AliceGame.AlicePlayerController", nullptr, "BreakableDelayPlayer");
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "BreakableDelayPawn");
    CHECK(player && pawn);
    if (!player || !pawn) return;
    put(player, "MyAlicePawn", pawn);
    put(shell, "APC", player);
    // BreakLastApart's cooked false branch schedules HideAndDestroy.
    put_bool(pawn, "bEnableTargetOnDestroyedActor", false);
    put_bool(shell, "bCollideActors", true);
    put_bool(shell, "bBlockActors", true);
    for (int i = 0; i < 4; ++i) CHECK(hit(2));
    CHECK_EQ(remaining(1), 0.f);
    CHECK(get_bool(shell, "bCollideActors"));
    CHECK(hit(2));
    CHECK_EQ(remaining(1), -2.f);
    CHECK(!get_bool(shell, "bCollideActors"));
    CHECK(!get_bool(shell, "bBlockActors"));
    CHECK(!get_bool(shell, "bHidden"));
    CHECK(get<Object*>(shell, "DropFactory") == nullptr);
    CHECK_NEAR(world.timer_rate(shell, names().make("HideAndDestroy"), shell), 0.1f, 1e-6);
}

static void check_breakable_contact(bool lifetime) {
    if (skip_if_no_data()) return;
    Fixture fixture;
    CHECK(fixture.load());
    if (!fixture.ok) return;
    auto* f = &fixture;
    auto& world = *f->world;
    auto* alice = world.spawn(f->lk.find_class("AliceGame.AlicePawn"), nullptr, {}, {}, {}, nullptr, nullptr);
    auto* controller = world.spawn(f->lk.find_class("AliceGame.AlicePlayerController"), nullptr, {}, {}, {},
                                   nullptr, nullptr);
    world.set_object(controller, "Pawn", alice);
    world.set_object(controller, "MyAlicePawn", alice);
    world.set_object(alice, "Controller", controller);
    auto* blade = f->make("AliceGame.VorpalBlade", nullptr, "BreakableContactBlade");
    auto* render = f->make("Engine.DrawBoxComponent", blade, "BreakableContactBounds");
    auto* shell = world.spawn(f->lk.find_class("AliceGame.GameBreakableActor"), nullptr, {},
                              {60, 0, 0}, {}, nullptr, nullptr);
    auto* game = f->make("AliceGame.AliceGameInfo", nullptr, "BreakableContactGame");
    auto* shell_component = shell ? get<Object*>(shell, "CollisionComponent") : nullptr;
    CHECK(alice && controller && blade && render && shell_component && game);
    if (!alice || !controller || !blade || !render || !shell_component || !game) return;

    auto* mesh_class = f->lk.find_class("Engine.StaticMesh");
    auto* mesh = static_cast<Object*>(nullptr);
    Vec3 local_center{}, local_extent{};
    for (auto* object : f->lk.objects()) {
        if (object && object->is_a(mesh_class) && collision_static_mesh_bounds(object, local_center, local_extent) &&
            local_extent.x > 0.f && local_extent.x < 40.f &&
            local_extent.y < 40.f && local_extent.z < 40.f) {
            mesh = object;
            break;
        }
    }
    CHECK(mesh);
    if (!mesh) return;
    put_bool(controller, "bIsPlayer", true);
    put(blade, "Instigator", alice);
    put(blade, "Mesh", render);
    put_bool(blade, "bMeleeWeaponAbility", true);
    put_bool(blade, "bMeleeAttackCollisionTestActive", true);
    put(blade, "WeaponMeleeRange", 300.f);
    auto* assets = prop(blade, "SelfCollisionPhysicsAsset");
    CHECK(assets);
    if (!assets) return;
    auto& array = *reinterpret_cast<ScriptArray*>(blade->props + assets->offset);
    array_resize(array, 0, prop_element_stride(prop_inner(assets)));
    put_bool(shell, "bCollideActors", true);
    put_bool(shell, "bHidden", false);
    put_bool(shell, "bCanBreakByAlice", true);
    put_bool(shell, "bCanBreakByNPC", false);
    put_bool(shell_component, "CollideActors", true);
    world.set_vec(shell, "DrawScale3D", {1, 1, 1});
    world.set_float(shell, "DrawScale", 1.f);
    world.set_vec(shell_component, "Scale3D", {1, 1, 1});
    world.set_float(shell_component, "Scale", 1.f);
    world.set_rot(shell_component, "Rotation", {});
    world.set_vec(shell_component, "Translation", {-local_center.x, -local_center.y, -local_center.z});

    auto* steps = prop(shell, "BreakableSteps");
    const Struct* type = nullptr;
    auto* row = steps ? grow_row(shell->props, steps, 0, &type) : nullptr;
    const auto* threshold = type ? type->find_prop(names().make("DamageThreshold")) : nullptr;
    CHECK(row && threshold);
    if (!row || !threshold) return;
    float remaining = 20.f;
    std::memcpy(row + threshold->offset, &remaining, sizeof remaining);
    const auto hit = [&](float weapon_center, float expected) {
        const Vec3 origin{weapon_center, 0, 0};
        const Vec3 extent{5, 5, 5};
        auto* bounds = prop(render, "Bounds");
        const auto* bounds_type = prop_struct_type(bounds);
        auto* center = bounds_type->find_prop(names().make("Origin"));
        auto* half_extent = bounds_type->find_prop(names().make("BoxExtent"));
        std::memcpy(render->props + bounds->offset + center->offset, &origin, sizeof origin);
        std::memcpy(render->props + bounds->offset + half_extent->offset, &extent, sizeof extent);
        weapon_melee_tick(world, blade);
        std::memcpy(&remaining, row + threshold->offset, sizeof remaining);
        CHECK_EQ(remaining, expected);
    };
    auto* previous_game = world.get_object(world.world_info(), "Game");
    world.set_object(world.world_info(), "Game", game);
    put(game, "GameDifficulty", 1.f);
    put(game, "AliceWeaponDamageMultiplier", std::array<float, 4>{1.f, 1.f, 1.f, 1.f});
    const ConfigDb config{{ConfigFile{"", "AliceWeapon.ini", "AliceWeapon", {
        ConfigSection{"AliceGame.VorpalBlade", {{"MeleeDamage[0]", "(DamageVelue[0]=5,DamageVelue[1]=5,DamageVelue[2]=5)"}}}
    }}}};
    world.set_game_config(config);
    put(blade, "WeaponLevel", int32_t(1));
    put(blade, "ComboMaxIndex", int32_t(3));
    put(blade, "CurrentComboState", uint8_t(3));
    CHECK(world.is_live(shell));
    CHECK(world.get_object(blade, "Instigator") == alice);
    CHECK(world.get_object(alice, "Controller") == controller);
    CHECK(world.get_bool(controller, "bIsPlayer"));
    CHECK(world.get_bool(shell, "bCanBreakByAlice"));
    int32_t damage = 0;
    CHECK(weapon_melee_damage(world, blade, alice, nullptr, false, &damage));
    CHECK_EQ(damage, 5);
    CHECK(prop(render, "Bounds"));
    const float boundary = 60.f + ((local_center.x - local_extent.x) - local_center.x) - 5.f;
    world.set_object(shell_component, "StaticMesh", nullptr);
    hit(boundary, 20.f);
    world.set_object(shell_component, "StaticMesh", mesh);
    hit(boundary - 1.f, 20.f);
    put_bool(controller, "bIsPlayer", false);
    hit(boundary, 20.f);
    put_bool(controller, "bIsPlayer", true);
    hit(boundary, 15.f);
    auto* clone = f->make("AliceGame.AliceClonePawn", nullptr, "BreakableContactClone");
    CHECK(clone);
    if (clone) {
        put(blade, "Instigator", clone);
        hit(boundary, 10.f);
    }
    CHECK(!get<Object*>(blade, "MeleeAttackActorList") ||
          get<Object*>(blade, "MeleeAttackActorList")->outer != blade);
    if (!lifetime) {
        put(blade, "Instigator", alice);
        put(blade, "CurrentCollisionPhysicsAssetID", int32_t(-1));
        auto* unused_asset = f->make("Engine.PhysicsAsset", nullptr, "UnselectedBreakableAsset");
        CHECK(unused_asset);
        add_object(blade, "SelfCollisionPhysicsAsset", unused_asset);
        world.set_vec(shell, "PrePivot", {10, 0, 0});
        hit(boundary - 10.f, 5.f);
        put_bool(shell_component, "AbsoluteTranslation", true);
        world.set_vec(shell, "Location", {600, 0, 0});
        // Absolute translation discards the parent's translation and pivot.
        hit(boundary - 60.f - 1.f, 5.f);
        hit(boundary - 60.f + 0.1f, 0.f);
        put(blade, "CurrentCollisionPhysicsAssetID", int32_t(100));
        // A selected but unusable asset cannot fall back to component bounds.
        hit(boundary - 60.f + 0.1f, 0.f);
    }
    if (lifetime) {
        auto* second = world.spawn(f->lk.find_class("AliceGame.GameBreakableActor"), nullptr, {},
                                   {600, 0, 0}, {}, nullptr, nullptr);
        auto* second_component = second ? get<Object*>(second, "CollisionComponent") : nullptr;
        auto* next_controller = f->make("AliceGame.AlicePlayerController", nullptr, "ReplacementController");
        CHECK(second_component && next_controller);
        if (!second_component || !next_controller) return;
        put_bool(next_controller, "bIsPlayer", true);
        put_bool(second, "bCollideActors", true);
        put_bool(second, "bCanBreakByAlice", true);
        put_bool(second_component, "CollideActors", true);
        put(second_component, "StaticMesh", mesh);
        world.set_vec(second, "DrawScale3D", {1, 1, 1});
        world.set_float(second, "DrawScale", 1.f);
        world.set_vec(second_component, "Scale3D", {1, 1, 1});
        world.set_float(second_component, "Scale", 1.f);
        world.set_rot(second_component, "Rotation", {});
        world.set_vec(second_component, "Translation", {-local_center.x, -local_center.y, -local_center.z});
        put(blade, "Instigator", alice);

        // A cooked receiver can mutate the world recursively. Bind a fixture
        // receiver with the same reflected parameters to exercise those edits.
        struct DamageCallback {
            Object* pawn;
            Object* blade;
            Object* mesh;
            Object* first;
            Object* next_controller;
            int mode = 0;
            int calls = 0;
            Object* last_instigator = nullptr;
        } callback{alice, blade, render, shell, next_controller};
        static DamageCallback* active = nullptr;
        active = &callback;
        auto* take_damage = f->vm->find_function(shell, names().make("TakeDamage"));
        CHECK(take_damage);
        if (!take_damage) { active = nullptr; return; }
        take_damage->func_flags |= FUNC_Native;
        take_damage->script.clear();
        CHECK(f->vm->register_native("AliceGame.GameBreakableActor.TakeDamage",
            [](Vm& vm, Frame& frame, Object* target, uint8_t*) {
                auto& context = *active;
                ++context.calls;
                (void)vm.get_int(frame);
                context.last_instigator = vm.get_object(frame);
                if (target != context.first) return;
                auto& world = *vm.world;
                if (context.mode == 1) {
                    world.destroy(context.blade);
                } else if (context.mode == 2) {
                    world.destroy(context.pawn);
                } else {
                    world.set_object(context.pawn, "Controller", context.next_controller);
                    world.set_vec(context.pawn, "Location", {600, 0, 0});
                    const Vec3 new_box{600, 0, 0};
                    put_struct_member(context.mesh, "Bounds", "Origin", &new_box, sizeof new_box);
                    world.destroy(target);
                }
            }));
        const auto place_weapon = [&](float x) {
            const Vec3 origin{x, 0, 0};
            put_struct_member(render, "Bounds", "Origin", &origin, sizeof origin);
        };
        place_weapon(boundary);
        weapon_melee_tick(world, blade);
        CHECK_EQ(callback.calls, 2);
        CHECK(callback.last_instigator == next_controller);

        // Both boxes now touch the blade. Losing the weapon or pawn in the
        // first event must prevent dispatch to the next surviving receiver.
        auto* last = world.spawn(f->lk.find_class("AliceGame.GameBreakableActor"), nullptr, {},
                                 {600, 0, 0}, {}, nullptr, nullptr);
        auto* last_component = last ? get<Object*>(last, "CollisionComponent") : nullptr;
        CHECK(last_component);
        if (!last_component) { active = nullptr; return; }
        put(last, "CollisionComponent", second_component);
        put_bool(last, "bCollideActors", true);
        put_bool(last, "bCanBreakByAlice", true);
        world.set_vec(last, "DrawScale3D", {1, 1, 1});
        world.set_float(last, "DrawScale", 1.f);
        callback.first = second;
        place_weapon(600.f);
        callback.calls = 0;
        callback.mode = 1;
        weapon_melee_tick(world, blade);
        CHECK_EQ(callback.calls, 1);
        CHECK(!world.is_live(blade));
        put_bool(blade, "bDeleteMe", false);
        callback.calls = 0;
        callback.mode = 2;
        weapon_melee_tick(world, blade);
        CHECK_EQ(callback.calls, 1);
        CHECK(!world.is_live(alice));
        active = nullptr;
    }
    world.set_object(world.world_info(), "Game", previous_game);
    world.destroy(shell);
    world.destroy(controller);
    world.destroy(alice);
}

// --- TV-0026 · Alice lock-on facing ------------------------------------------
namespace {

struct LockRig {
    Object* alice = nullptr;
    Object* controller = nullptr;
    Function* delta = nullptr;
};

LockRig lock_rig(Fixture& f) {
    World& world = *f.world;
    LockRig rig;
    rig.alice = world.spawn(f.lk.find_class("AliceGame.AlicePawn"), nullptr, {}, {0, 0, 0}, {}, nullptr, nullptr);
    rig.controller = world.spawn(f.lk.find_class("AliceGame.AlicePlayerController"), nullptr, {}, {}, {}, nullptr,
                                 nullptr);
    rig.delta = static_cast<Function*>(f.lk.find("AliceGame.AlicePlayerController.PlayerLockOnTarget.UpdateLockonDeltaRot"));
    if (rig.alice && rig.controller) {
        world.set_object(rig.controller, "Pawn", rig.alice);
        world.set_object(rig.controller, "MyAlicePawn", rig.alice);
        world.set_object(rig.alice, "Controller", rig.controller);
        world.set_rot(rig.alice, "Rotation", {0, 0, 0});
    }
    return rig;
}

int32_t run_delta(Fixture& f, const LockRig& rig) {
    std::vector<uint8_t> parms(size_t(std::max(rig.delta->props_size, 1)));
    try {
        f.vm->call(rig.controller, rig.delta, parms.data());
    } catch (const VmError& e) {
        std::printf("    UpdateLockonDeltaRot: %s\n", e.message.c_str());
        CHECK(false);
    }
    return get<int32_t>(rig.controller, "LockonModeDeltaYaw");
}

}  // namespace

// neutral-left-stick-still-faces-npc: the locked state's delta faces the
// NPC, and the Walking tail adds the whole delta with no DeltaTime factor.
TEST(w1_tv0026_neutral_left_stick_still_faces_npc) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* npc = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {}, {0, 300, 90}, {},
                              nullptr, nullptr);
    CHECK(rig.alice && rig.controller && rig.delta && npc);
    if (!rig.alice || !rig.controller || !rig.delta || !npc) return;
    world.set_object(rig.controller, "TargetingActor", npc);
    put_struct_member(rig.controller, "TargetNPCSocket", "Pawn", &npc, sizeof npc);
    CHECK_EQ(run_delta(*f, rig), 16384);
    // The global UpdateLockonDeltaRot is empty, so the stored delta remains
    // for the tail; two different frame lengths give the same yaw.
    for (int frame = 0; frame < 2; ++frame) {
        world.set_rot(rig.alice, "Rotation", {0, 0, 0});
        alice_lockon_walking_tail(world, rig.alice);
        CHECK_EQ(world.get_rot(rig.alice, "Rotation").yaw, 16384);
    }
    world.destroy(npc);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_tv0026_special_move_facing_strict_distance_gate) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    CHECK(rig.alice && rig.controller && rig.delta);
    if (!rig.alice || !rig.controller || !rig.delta) return;
    put(rig.alice, "SpecialMove", uint8_t(1));
    put_bool(rig.alice, "bEndingSpecialMove", false);
    put_bool(rig.alice, "bAllowFacingTargetInSpeicalMove", true);
    put(rig.alice, "AdditionalOffsetForAutoRotateDistanceCheck", 20.f);
    Object* alice_cylinder = get<Object*>(rig.alice, "CylinderComponent");
    CHECK(alice_cylinder);
    if (alice_cylinder) world.set_float(alice_cylinder, "CollisionRadius", 30.f);
    // The distance helper is local to PlayerLockOnTarget.
    try {
        f->vm->goto_state(rig.controller, names().make("PlayerLockOnTarget"), Name{}, false, false);
    } catch (const VmError& e) {
        std::printf("    GotoState: %s\n", e.message.c_str());
    }
    const int32_t expected[] = {0, 16384};
    const float y[] = {80.f, 81.f};
    for (int i = 0; i < 2; ++i) {
        Object* npc = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {}, {0, y[i], 0},
                                  {}, nullptr, nullptr);
        CHECK(npc);
        if (!npc) continue;
        Object* cylinder = get<Object*>(npc, "CylinderComponent");
        CHECK(cylinder);
        if (cylinder) world.set_float(cylinder, "CollisionRadius", 30.f);
        world.set_object(rig.controller, "TargetingActor", npc);
        put_struct_member(rig.controller, "TargetNPCSocket", "Pawn", &npc, sizeof npc);
        put(rig.controller, "LockonModeDeltaYaw", int32_t(123));
        CHECK_EQ(run_delta(*f, rig), expected[i]);
        world.destroy(npc);
    }
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_tv0026_backward_diagonal_vorpal_strafe_speed) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* input = f->make("AliceGame.AlicePlayerInput", rig.controller, "TestStrafeInput");
    Object* blade = world.spawn(f->lk.find_class("AliceGame.VorpalBlade"), nullptr, {}, {}, {}, nullptr, nullptr);
    Function* speed = static_cast<Function*>(f->lk.find("AliceGame.AlicePawn.GetMaxStrafeSpeed"));
    CHECK(rig.alice && rig.controller && input && blade && speed);
    if (!rig.alice || !rig.controller || !input || !blade || !speed) return;
    world.set_object(rig.controller, "PlayerInput", input);
    world.set_object(rig.alice, "Weapon", blade);
    world.set_object(blade, "Instigator", rig.alice);
    world.set_object(blade, "Owner", rig.alice);
    put(input, "aForward", -1.f);
    put(input, "aStrafe", 1.f);
    std::vector<uint8_t> parms(size_t(std::max(speed->props_size, 1)));
    f->vm->call(rig.alice, speed, parms.data());
    float result = 0;
    if (speed->return_prop) std::memcpy(&result, parms.data() + speed->return_prop->offset, sizeof result);
    CHECK(std::fabs(result - 316.227766f) < 0.001f);
    world.set_object(rig.alice, "Weapon", nullptr);
    world.destroy(blade);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_combo_notifies_dispatch_to_weapon_or_controller) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* blade = world.spawn(f->lk.find_class("AliceGame.VorpalBlade"), nullptr, {}, {}, {}, nullptr, nullptr);
    Object* start = f->make("AliceGame.AliceAnimNotify_ComboInputAcceptStart", nullptr, "TestComboStart");
    Object* finish = f->make("AliceGame.AliceAnimNotify_ComboInputAcceptFinish", nullptr, "TestComboFinish");
    Object* blending = f->make("AliceGame.AliceAnimNotify_ComboBlendingStart", nullptr, "TestComboBlend");
    CHECK(rig.alice && rig.controller && blade && start && finish && blending);
    if (!rig.alice || !rig.controller || !blade || !start || !finish || !blending) return;
    world.set_object(rig.alice, "Weapon", blade);
    world.set_object(blade, "Instigator", rig.alice);
    world.set_object(blade, "Owner", rig.alice);
    CHECK(alice_combo_notify(world, rig.alice, start));
    CHECK(get_bool(blade, "FlagComboInputAcceptStart"));
    CHECK(!get_bool(rig.controller, "FlagComboInputAcceptStart"));
    CHECK(alice_combo_notify(world, rig.alice, finish));
    CHECK(get_bool(blade, "FlagComboInputAcceptFinish"));
    CHECK(!get_bool(blade, "FlagComboInputAcceptStart"));
    CHECK(alice_combo_notify(world, rig.alice, blending));
    CHECK(get_bool(blade, "FlagComboBlendingStart"));
    put_bool(start, "bAffectDodge", true);
    CHECK(alice_combo_notify(world, rig.alice, start));
    CHECK(get_bool(rig.controller, "FlagComboInputAcceptStart"));
    CHECK(!get_bool(rig.controller, "FlagComboInputAcceptFinish"));
    // Not a combo notify.
    CHECK(!alice_combo_notify(world, rig.alice, rig.controller));
    world.set_object(rig.alice, "Weapon", nullptr);
    world.destroy(blade);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_tv0032_weapon_blend_consumes_buffer_only_walking) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (bool walking : {true, false}) {
        LockRig rig = lock_rig(*f);
        Object* blade = world.spawn(f->lk.find_class("AliceGame.VorpalBlade"), nullptr, {}, {}, {}, nullptr, nullptr);
        Object* blend = f->make("AliceGame.AliceAnimNotify_ComboBlendingStart", nullptr, "TestBlendBuffer");
        CHECK(rig.alice && blade && blend);
        if (!rig.alice || !blade || !blend) return;
        world.set_object(rig.alice, "Weapon", blade);
        world.set_object(blade, "Instigator", rig.alice);
        world.set_object(blade, "Owner", rig.alice);
        world.set_byte(rig.alice, "Physics", walking ? 1 : 2);
        put_bool(blade, "FlagHasComboInputBeforeBlendingStart", true);
        CHECK(alice_combo_notify(world, rig.alice, blend));
        CHECK_EQ(get_bool(blade, "FlagComboBlendingStart"), !walking);
        CHECK_EQ(get_bool(blade, "FlagHasComboInputBeforeBlendingStart"), !walking);
        world.set_object(rig.alice, "Weapon", nullptr);
        world.destroy(blade);
        world.destroy(rig.controller);
        world.destroy(rig.alice);
    }
}

TEST(w1_allow_facing_notify_copies_the_pawn_flag) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* notify = f->make("AliceGame.AliceAnimNotify_AllowFacingTarget", nullptr, "TestAllowFacing");
    CHECK(rig.alice && notify);
    if (!rig.alice || !notify) return;
    world.set_rot(rig.alice, "Rotation", {0, 1234, 0});
    put_bool(rig.alice, "bSlideOffPawnWhenFalling", true);
    for (bool allow : {false, true, false}) {
        put_bool(notify, "bAllowFacingTargetInSpecialMove", allow);
        CHECK(alice_allow_facing_notify(world, rig.alice, notify));
        CHECK_EQ(get_bool(rig.alice, "bAllowFacingTargetInSpeicalMove"), allow);
    }
    CHECK(get_bool(rig.alice, "bSlideOffPawnWhenFalling"));
    CHECK_EQ(world.get_rot(rig.alice, "Rotation").yaw, 1234);
    CHECK(!alice_allow_facing_notify(world, rig.alice, rig.controller));
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_slide_to_target_arms_and_drives_the_pawn) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* npc = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {}, {300, 0, 0}, {},
                              nullptr, nullptr);
    Object* notify = f->make("Engine.AnimNotify_SlideToTarget", nullptr, "TestSlideToTarget");
    Object* mesh = rig.alice ? get<Object*>(rig.alice, "Mesh") : nullptr;
    CHECK(rig.alice && rig.controller && npc && notify && mesh);
    if (!rig.alice || !rig.controller || !npc || !notify || !mesh) return;
    world.set_object(rig.controller, "TargetingActor", npc);
    const float alice_radius = world.get_float(get<Object*>(rig.alice, "CylinderComponent"), "CollisionRadius");
    const float npc_radius = world.get_float(get<Object*>(npc, "CylinderComponent"), "CollisionRadius");
    const float duration = 0.250067f;
    const Vec3 sampled{0, 24.2f, 0};
    // Force-max lane: 150 along the direction to the NPC.
    put(notify, "MaxDistance", 150.f);
    put_bool(notify, "bSlideToMaxDistance", true);
    put_bool(notify, "bDistanceLimit", false);  // the Attack_1_A instance's value
    CHECK(anim_notify_slide_to_target(world, rig.alice, notify, sampled, duration));
    CHECK(get_bool(rig.alice, "bSlidingToTarget"));
    CHECK_NEAR(world.get_vec(rig.alice, "SlideToTargetDeltaPos").x, 150.f, 1e-3);
    CHECK_NEAR(world.get_vec(rig.alice, "SlideToTargetDeltaVel").x, 150.f / duration, 1e-2);
    CHECK_NEAR(world.get_float(rig.alice, "SlideToTargetDuration"), duration, 1e-6);
    // Gap lane: the clearance gap minus the RefBox travel.
    put(notify, "MaxDistance", 1000.f);
    put_bool(notify, "bSlideToMaxDistance", false);
    CHECK(anim_notify_slide_to_target(world, rig.alice, notify, sampled, duration));
    CHECK_NEAR(world.get_vec(rig.alice, "SlideToTargetDeltaPos").x, 300.f - alice_radius - npc_radius - 24.2f, 1e-2);
    // A distance limit rejects a gap beyond MaxDistance and arms nothing.
    put(notify, "MaxDistance", 100.f);
    put_bool(notify, "bDistanceLimit", true);
    world.set_bool(rig.alice, "bSlidingToTarget", false);
    CHECK(!anim_notify_slide_to_target(world, rig.alice, notify, sampled, duration));
    CHECK(!get_bool(rig.alice, "bSlidingToTarget"));
    // Consumer: two frames of DeltaVel for a 0.04 s slide at 1/30 s.
    world.set_bool(rig.alice, "bSlidingToTarget", true);
    world.set_float(rig.alice, "SlideToTargetDuration", 0.04f);
    world.set_float(rig.alice, "SlideToTargetTimeAccumulated", 0.f);
    world.set_vec(rig.alice, "SlideToTargetDeltaVel", {1000, 0, 0});
    world.set_byte(mesh, "RootMotionMode", 3);
    world.set_byte(mesh, "PreviousRMM", 3);
    world.set_byte(rig.alice, "Physics", 1);
    world.set_vec(rig.alice, "Location", {0, 0, 100});
    tick_pawn(world, rig.alice, 1.f / 30.f);
    CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 1000.f, 1e-2);
    CHECK(get_bool(rig.alice, "bSlidingToTarget"));
    tick_pawn(world, rig.alice, 1.f / 30.f);
    CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 1000.f, 1e-2);
    CHECK(!get_bool(rig.alice, "bSlidingToTarget"));
    CHECK_EQ(world.get_float(rig.alice, "SlideToTargetDuration"), 0.f);
    tick_pawn(world, rig.alice, 1.f / 30.f);
    CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 0.f, 1e-2);
    world.set_byte(mesh, "RootMotionMode", 0);
    world.destroy(npc);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_tv0035_vorpal_breakable_contact_requires_inclusive_asset_overlap) {
    check_breakable_contact(false);
}

TEST(w1_breakable_contact_refreshes_after_recursive_damage_events) {
    check_breakable_contact(true);
}

TEST(w1_pawn_sweep_skips_based_descendants_and_safely_normalizes) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    LockRig rig = lock_rig(*f);
    auto* rider = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {},
                              {150, 0, 0}, {}, nullptr, nullptr);
    auto* intermediate = f->make("Engine.Actor", nullptr, "IntermediateBase");
    CHECK(rig.alice && rider && intermediate);
    if (!rig.alice || !rider || !intermediate) return;
    for (auto* pawn : {rig.alice, rider}) {
        put_bool(pawn, "bCollideActors", true);
        put_bool(pawn, "bBlockActors", true);
    }
    CollisionHit hit;
    const auto sweep = [&] { return actor_blocking_sweep(world, rig.alice, {}, {225, 0, 0}, 34, 79, &hit); };
    CHECK(sweep());
    CHECK(hit.actor == rider);
    put(intermediate, "Base", rig.alice);
    put(rider, "Base", intermediate);
    CHECK(!sweep());
    put(rider, "Base", static_cast<Object*>(nullptr));
    world.set_vec(rider, "Location", {});
    CHECK(actor_blocking_sweep(world, rig.alice, {0.00005f, 0, 0}, {-10000, 0, 0}, 34, 79, &hit));
    CHECK_EQ(hit.time, 0.f);
    CHECK_EQ(hit.normal.x, 0.f);
    CHECK_EQ(hit.normal.y, 0.f);
    CHECK_EQ(hit.normal.z, 0.f);
    world.destroy(rider);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_attack5_slide_sweeps_wall_and_pawn) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* grunt = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr,
                                {}, {175.f, 0.f, 0.f}, {}, nullptr, nullptr);
    Object* mesh = rig.alice ? get<Object*>(rig.alice, "Mesh") : nullptr;
    Object* cylinder = rig.alice ? get<Object*>(rig.alice, "CylinderComponent") : nullptr;
    Object* grunt_cylinder = grunt ? get<Object*>(grunt, "CylinderComponent") : nullptr;
    CHECK(mesh && cylinder && grunt_cylinder);
    if (!mesh || !cylinder || !grunt_cylinder) return;
    const float radius = world.get_float(cylinder, "CollisionRadius");
    const float height = world.get_float(cylinder, "CollisionHeight");
    const float grunt_radius = world.get_float(grunt_cylinder, "CollisionRadius");
    const float grunt_height = world.get_float(grunt_cylinder, "CollisionHeight");
    for (Object* pawn : {rig.alice, grunt}) {
        world.set_bool(pawn, "bCollideActors", true);
        world.set_bool(pawn, "bBlockActors", true);
    }
    world.set_vec(grunt, "Location", {175.f, 0.f, grunt_height});
    world.set_byte(mesh, "RootMotionMode", 3);
    world.set_byte(mesh, "PreviousRMM", 3);

    enum class Obstacle { Wall, Pawn, StepAndPawn };
    for (auto obstacle : {Obstacle::Wall, Obstacle::Pawn, Obstacle::StepAndPawn}) {
        const bool wall = obstacle == Obstacle::Wall;
        GeometryCollisionWorld collision;
        collision.geometry.add_box({0, 0, -10}, {1000, 1000, 10});
        if (wall) collision.geometry.add_box({100, 0, 200}, {1, 200, 200});
        if (obstacle == Obstacle::StepAndPawn)
            collision.geometry.add_box({236, 0, 10}, {180, 200, 10});
        collision.geometry.finalize();
        set_collision_world(&collision);
        world.set_vec(rig.alice, "Location", {0.f, 0.f, height});
        world.set_byte(rig.alice, "Physics", PHYS_Walking);
        world.set_bool(rig.alice, "bSlidingToTarget", true);
        world.set_float(rig.alice, "SlideToTargetDuration", 0.04f);
        world.set_float(rig.alice, "SlideToTargetTimeAccumulated", 0.f);
        world.set_vec(rig.alice, "SlideToTargetDeltaVel", {225.f / 0.04f, 0.f, 0.f});

        // At 30 Hz the first step already exceeds either contact distance.
        // The crossing tick also sweeps the full requested velocity.
        for (int step = 0; step < 2; ++step) tick_pawn(world, rig.alice, 1.f / 30.f);
        const float stop = wall ? 99.f - radius * 0.70710678f
                                : 175.f - grunt_radius - radius * 1.001f;
        CHECK_NEAR(world.get_vec(rig.alice, "Location").x, stop, 0.5f);
        CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 0.f, 0.1f);
        CHECK(pawn_movement_info(rig.alice).last_wall_actor == (wall ? nullptr : grunt));
        CHECK(!world.get_bool(rig.alice, "bSlidingToTarget"));
        set_collision_world(nullptr);
    }
    world.destroy(grunt);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_falling_root_motion_sweeps_wall) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* mesh = rig.alice ? get<Object*>(rig.alice, "Mesh") : nullptr;
    Object* cylinder = rig.alice ? get<Object*>(rig.alice, "CylinderComponent") : nullptr;
    CHECK(mesh && cylinder);
    if (!mesh || !cylinder) return;
    GeometryCollisionWorld collision;
    collision.geometry.add_box({100, 0, 200}, {1, 200, 200});
    collision.geometry.finalize();
    set_collision_world(&collision);
    world.set_vec(rig.alice, "Location", {0.f, 0.f, 250.f});
    world.set_byte(rig.alice, "Physics", PHYS_Falling);
    world.set_byte(mesh, "RootMotionMode", 3);
    world.set_byte(mesh, "PreviousRMM", 3);
    const Vec3 delta{225.f, 0.f, 100.f};
    put_struct_member(mesh, "RootMotionDelta", "Translation", &delta, sizeof delta);
    tick_pawn(world, rig.alice, 0.04f);
    const Vec3 location = world.get_vec(rig.alice, "Location");
    const float radius = world.get_float(cylinder, "CollisionRadius");
    CHECK_NEAR(location.x, 99.f - radius * 0.70710678f, 0.5f);
    CHECK(location.z < 250.f);
    CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 0.f, 0.1f);
    set_collision_world(nullptr);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_tv0026_target_slot_or_stale_delta) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* other = world.spawn(f->lk.find_class("Engine.Emitter"), nullptr, {}, {-100, 0, 0}, {}, nullptr, nullptr);
    CHECK(rig.alice && rig.controller && rig.delta && other);
    if (!rig.alice || !rig.controller || !rig.delta || !other) return;
    put(rig.controller, "LockonModeDeltaYaw", int32_t(123));
    world.set_object(rig.controller, "TargetingActor", nullptr);
    CHECK_EQ(run_delta(*f, rig), 0);
    put(rig.controller, "LockonModeDeltaYaw", int32_t(123));
    world.set_object(rig.controller, "TargetingActor", other);
    CHECK_EQ(run_delta(*f, rig), 123);
    put_struct_member(rig.controller, "TargetSMAInfo", "Actor", &other, sizeof other);
    const Vec3 point{-100, 0, 0};
    put_struct_member(rig.controller, "TargetSMAInfo", "CollisionLockOnLoc", &point, sizeof point);
    CHECK_EQ(run_delta(*f, rig) & 65535, 32768);
    world.destroy(other);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_streamed_sublevel_reads_shared_mesh_from_cooked_retention) {
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    const char* image = std::getenv("AMR_W1_NATIVE_RETENTION");
    if (!dir || !image || !*image) {
        amrtest::skip("W1 console packages and cooked W1 NRM1 are required");
        return;
    }
    const std::string persistent = "Chapter1_W1_P";
    const std::string sublevel = "Chapter1_W1_Cin_Shrink";
    std::string error;
    NativeRetention manifest;
    const auto opened = manifest.open(image, persistent, error);
    CHECK(opened == NativeRetention::Open::Ready);
    if (opened != NativeRetention::Open::Ready) return;

    Linker lk;
    auto load = [&](const std::string& name, std::string* err) {
        return Package::load_file(std::string(dir) + "/" + name + ".upk", Package::Mode::kStream, err);
    };
    for (const char* n : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                          "AliceGame", "Chapter1_W1_P"}) {
        auto p = load(n, &error);
        CHECK(p && manifest.validate(*p, error));
        if (!p || !manifest.validate(*p, error)) return;
        lk.add_package(std::move(p));
    }
    CHECK(lk.link());
    CHECK(instantiate_all(lk, nullptr));

    Object* cat = lk.find("CH_CheshireCat.SK_CheshireCat");
    CHECK(cat && cat->package && cat->package->name() == "AliceGame");
    if (!cat || !cat->package) return;
    const auto index = size_t(cat->export_index);
    const auto startup_walk = animtree_legacy_level_selection(lk, {persistent});
    CHECK(std::find(startup_walk.begin(), startup_walk.end(), cat) == startup_walk.end());
    CHECK_EQ(cat->package->retained_native_export_bytes(index), size_t(0));

    Vm vm(lk);
    World world(lk, vm);
    const bool adopted = world.adopt_levels({persistent}, &error);
    CHECK(adopted);
    if (!adopted) return;
    Streaming streaming(lk, vm, world);
    streaming.set_loader(load);
    streaming.set_release_packages(true);
    streaming.set_native_retention(&manifest);
    const bool initialized = streaming.initialize({persistent}, &error);
    CHECK(initialized);
    if (!initialized) return;
    for (const auto& p : lk.packages()) manifest.stage(lk, *p);
    streaming.release_package_bytes();
    CHECK(cat->package->released());
    CHECK(cat->package->retained_native_export_bytes(index) > 0);

    const auto before = io_counters();
    (void)take_native_export_errors();
    CHECK(streaming.request(sublevel, true));
    streaming.tick(1);
    CHECK(streaming.level_loaded(sublevel));
    const auto later_walk = animtree_legacy_level_selection(lk, {sublevel});
    CHECK(std::find(later_walk.begin(), later_walk.end(), cat) != later_walk.end());

    SkelMesh decoded;
    CHECK(load_skeletal_mesh(lk, cat, &decoded, &error));
    CHECK(!decoded.bones.empty());
    CHECK_EQ(cat->package->retained_native_export_bytes(index), size_t(0));
    CHECK(take_native_export_errors().empty());
    CHECK_EQ(io_delta(before).native_reopens, uint64_t(0));
}

TEST(w1_tv0030_phat_collision_edits_components_independently) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameDoomGrubPawn", nullptr, "TV0030PhatPawn");
    auto* cylinder = f->make("Engine.CylinderComponent", pawn, "TV0030PhatCylinder");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TV0030PhatMesh");
    CHECK(pawn && cylinder && mesh);
    if (!(pawn && cylinder && mesh)) return;
    put(pawn, "CylinderComponent", cylinder);
    put(pawn, "Mesh", mesh);
    w.set_byte(pawn, "Physics", 2);
    w.set_bool(cylinder, "BlockActors", true);
    w.set_bool(cylinder, "CollideActors", true);
    w.set_bool(mesh, "BlockZeroExtent", false);
    w.set_bool(mesh, "BlockNonZeroExtent", false);
    CHECK(call(w, pawn, "EnableKynapsePawnPhysicalAssetCollision", {}));
    CHECK(!w.get_bool(cylinder, "BlockActors"));
    CHECK(w.get_bool(cylinder, "CollideActors"));
    CHECK(!w.get_bool(mesh, "BlockZeroExtent"));
    CHECK(w.get_bool(mesh, "BlockNonZeroExtent"));
    CHECK_EQ(w.get_byte(pawn, "Physics"), 2);
    put<Object*>(pawn, "CylinderComponent", nullptr);
    w.set_bool(mesh, "BlockNonZeroExtent", false);
    CHECK(call(w, pawn, "EnableKynapsePawnPhysicalAssetCollision", {}));
    CHECK(w.get_bool(mesh, "BlockNonZeroExtent"));
}

TEST(w1_tv0030_shield_rows_require_availability_and_active_state) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameMadcapPawn", nullptr, "TV0030ShieldPawn");
    CHECK(pawn);
    if (!(pawn)) return;
    Struct* rows = nullptr;
    auto* second = link(pawn, "ShieldComponentsArray", 1, &rows);
    CHECK(second && rows);
    if (!(second && rows)) return;
    auto* first = link(pawn, "ShieldComponentsArray", 0, &rows);
    auto* available = member(rows, "bAvaliable");
    auto* active = member(rows, "bInShield");
    CHECK(first && available && active);
    if (!(first && available && active)) return;
    bool_set(available, first + available->offset, true);
    bool_set(available, second + available->offset, false);
    bool_set(active, first + active->offset, false);
    bool_set(active, second + active->offset, true);
    CHECK(!npc_can_shield(w, pawn));
    npc_set_shield_active(w, pawn, -1, true);
    npc_set_shield_active(w, pawn, 2, true);
    CHECK(!npc_can_shield(w, pawn));
    npc_set_shield_active(w, pawn, 1, true);
    CHECK(!bool_get(active, second + active->offset));
    npc_set_shield_active(w, pawn, 0, true);
    CHECK(npc_is_shield_active(w, pawn, 0));
    CHECK(npc_can_shield(w, pawn));
    npc_set_shield_active(w, pawn, 0, false);
    CHECK(!npc_can_shield(w, pawn));
    CHECK(bool_get(available, first + available->offset));
}

TEST(w1_tv0030_grub_root_motion_notify_changes_the_live_mesh_not_actor_physics) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameDoomGrubPawn", nullptr, "TV0030RootPawn");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TV0030RootMesh");
    auto* notify = f->make("AliceGame.AliceAnimNotify_SetRootMotionMode", nullptr, "TV0030RootNotify");
    CHECK(pawn && mesh && notify);
    if (!pawn || !mesh || !notify) return;
    put(pawn, "Mesh", mesh);
    w.set_byte(pawn, "Physics", 1);
    w.set_byte(notify, "NewRMM", 3);
    CHECK(npc_native_notify(w, nullptr, notify));
    CHECK(npc_native_notify(w, pawn, notify));
    CHECK_EQ(w.get_byte(mesh, "RootMotionMode"), 3);
    CHECK_EQ(w.get_byte(pawn, "Physics"), 1);
}

TEST(w1_tv0030_npc_range_socket_draws_only_for_a_multi_entry_interval) {
    static uint32_t draws = 0;
    draws = 0;
    const auto draw = +[]() -> uint32_t { ++draws; return 7; };
    CHECK_EQ(npc_random_range_socket(3, 5, draw), 4);
    CHECK_EQ(draws, 1u);
    CHECK_EQ(npc_random_range_socket(6, 6, draw), 6);
    CHECK_EQ(npc_random_range_socket(9, 3, draw), 9);
    CHECK_EQ(draws, 1u);
}

TEST(w1_tv0030_npc_radius_and_range_notifies_skip_without_inventory) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "TV0030RangePawn");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TV0030RangeMesh");
    auto* range = f->make("AliceGame.AliceAnimNotify_NPCRangeFireLauch", nullptr, "TV0030RangeNotify");
    auto* radius = f->make("AliceGame.AliceAnimNotify_TriggerRadiusDamage", nullptr, "TV0030RadiusNotify");
    CHECK(pawn && mesh && range && radius);
    if (!pawn || !mesh || !range || !radius) return;
    put(pawn, "Mesh", mesh);
    put<Object*>(pawn, "InvManager", nullptr);
    auto* cls = f->lk.find_class("AliceGame.NPCWeapon_EyePot_Range");
    put(range, "WeaponClass", cls);
    put(radius, "WeaponClass", cls);
    const auto errors = w.event_errors().size();
    const auto notes = w.notes().size();
    CHECK(npc_native_notify(w, pawn, range));
    CHECK(npc_native_notify(w, pawn, radius));
    CHECK_EQ(w.event_errors().size(), errors);
    CHECK_EQ(w.notes().size(), notes);
}

// Hand-transcribed retail vectors (TV-0046). These invoke the same decisions
// as the live collision and projectile lanes, without requiring the packages.
TEST(w1_tv0046_vorpal_shield_lane) {
    struct Case { std::vector<int> rows; int body; MeleeLane lane; int row; };
    const Case vectors[] = {
        {{0}, 0, MeleeLane::Shield, 0}, // f111-shield-overlap-body-overlap
        {{0}, 1, MeleeLane::Shield, 0}, // f111-shield-overlap-body-miss
        {{0}, 2, MeleeLane::Shield, 0}, // f111-shield-overlap-body-unavailable
        {{1}, 0, MeleeLane::Shield, 0}, // f111-shield-tested-miss-body-overlap
        {{1}, 1, MeleeLane::Neither, -1}, // f111-both-miss
        {{2}, 0, MeleeLane::Body, -1}, // f111-unavailable-shield-body-overlap
        {{2}, 2, MeleeLane::Neither, -1}, // f111-both-unavailable
        {{1, 0, 0}, 0, MeleeLane::Shield, 1}, // f111-first-overlap-wins
        {{1, 1, 2}, 0, MeleeLane::Shield, 1}, // f111-last-usable-miss-wins
        {{2, 2}, 0, MeleeLane::Body, -1}, // f111-no-admitted-shield
    };
    for (const auto& test : vectors) {
        ShieldSelection selected;
        for (size_t i = 0; i < test.rows.size(); ++i)
            if (selected.consider(ShieldTest(test.rows[i]), int32_t(i))) break;
        const auto lane = vorpal_primary_lane(selected.test, ShieldTest(test.body));
        CHECK(lane == test.lane);
        CHECK_EQ(lane == MeleeLane::Shield ? selected.row : -1, test.row);
    }
}

TEST(w1_tv0046_strict_shield_facing_and_effect_admission) {
    CHECK(vorpal_front_angles({32768, 32768, 0}, {}, {}, 45.f, 90.f, 9.9e-05f) == true); // near-coincident-bypasses-angle
    CHECK(vorpal_front_angles({0, 32768, 0}, {}, {}, 45.f, 90.f, 0.000101f) == false); // outside-near-coincident-opposite
    CHECK(vorpal_front_angles({0, 8191, 0}, {}, {}, 45.f, 90.f, 10000.f) == true); // bLocked-yaw-inner
    CHECK(vorpal_front_angles({0, 8192, 0}, {}, {}, 45.f, 90.f, 10000.f) == false); // bLocked-yaw-outer
    CHECK(vorpal_front_angles({16381, 0, 0}, {}, {}, 45.f, 90.f, 10000.f) == true); // bLocked-pitch-inner
    CHECK(vorpal_front_angles({16382, 0, 0}, {}, {}, 45.f, 90.f, 10000.f) == false); // bLocked-pitch-outer
    CHECK(vorpal_front_angles({0, 32768, 0}, {}, {}, 180.f, 180.f, 10000.f) == false); // fallback-directly-behind
    CHECK(vorpal_shield_fx(MeleeLane::Shield, 2, false, 12) == true); // shield-fx-material-dispatch
    CHECK(vorpal_shield_fx(MeleeLane::Shield, 2, true, 12) == false); // shield-fx-suppression
    CHECK(vorpal_shield_fx(MeleeLane::Shield, 2, true, -1) == true); // skip-bit-without-package
    CHECK(vorpal_shield_fx(MeleeLane::Shield, 0, false, -1) == false); // skip-if-aux-returned-zero
    CHECK(vorpal_shield_fx(MeleeLane::Body, 2, false, -1) == false); // body-does-not-play-shield-fx
}

TEST(w1_tv0046_eyepot_trace_and_direct_contact) {
    const auto flat = npc_projectile_trace_init({}, {1400.f, 0.f, 0.f}, {1400.f, 300.f, 0.f}, 1400.f, 4000.f, true);
    CHECK_EQ(flat.destination.x, 1400.f);
    CHECK_EQ(flat.destination.y, 0.f);
    CHECK_EQ(flat.velocity.x, 1400.f);
    CHECK_EQ(flat.acceleration.x, 0.f);
    CHECK_EQ(flat.flight_time, 1.f);
    CHECK_EQ(flat.life_span, 3.f);
    const auto tall = npc_projectile_trace_init({}, {1400.f, 0.f, 0.f}, {1050.f, 300.f, 1400.f}, 1400.f, 4000.f, true);
    CHECK_EQ(tall.destination.x, 1050.f);
    CHECK_EQ(tall.destination.y, 0.f);
    CHECK_EQ(tall.destination.z, 1400.f);
    CHECK(std::abs(tall.velocity.x - 2333.3333f) < .002f);
    CHECK(std::abs(tall.acceleration.x - -2389.3333f) < .002f);
    CHECK(std::abs(tall.acceleration.z - 1792.f) < .002f);
    CHECK_EQ(tall.flight_time, 1.25f);
    CHECK_EQ(tall.life_span, 3.25f);
    CHECK(std::abs(npc_projectile_flight_time(.01f, .02f) - -.01f) < .00001f);
    CHECK(npc_projectile_direct_overlap({}, {20,0,0}, {{12,-2,-1},{18,2,1},true}));
    CHECK(!npc_projectile_direct_overlap({}, {20,0,0}, {{12,1,-1},{18,3,1},true}));
    CHECK_EQ(npc_projectile_direct_damage(8.f, 0, false), 8);
    CHECK_EQ(npc_projectile_direct_damage(8.f, 0, true), 0);
    CHECK(npc_projectile_class_admitted(false, true, true, false));
    CHECK(npc_projectile_class_admitted(false, false, false, true));
    CHECK(!npc_projectile_class_admitted(true, true, true, false));
    CHECK(!npc_projectile_class_admitted(false, false, true, false));
}

TEST(w1_tv0046_shield_box_edge_and_gap) {
    const MeleeBounds blade{{0,0,0},{4,2,2},true};
    CHECK(melee_bounds_overlap(blade, {{4,1,-1},{6,3,1},true}));
    CHECK(!melee_bounds_overlap(blade, {{4.01f,1,-1},{6,3,1},true}));
}

TEST(w1_tv0046_eyepot_component_pose) {
    auto* f = ready();
    if (!f) return;
    auto* pawn = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "TV0046SocketPawn");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TV0046SocketMesh");
    CHECK(pawn && mesh);
    if (!pawn || !mesh) return;
    auto& w = *f->world;
    w.set_vec(pawn, "Location", {100,200,300});
    w.set_rot(pawn, "Rotation", {0,16384,0});
    w.set_float(pawn, "DrawScale", 1.f);
    w.set_vec(pawn, "DrawScale3D", {1,1,1});
    w.set_float(mesh, "Scale", 1.15f);
    w.set_vec(mesh, "Scale3D", {1,1,1});
    Vec3 point{15.71178055f,0,0};
    Vec3 forward{1,0,0};
    CHECK(animtree_component_to_world(w, mesh, pawn, &point));
    CHECK(animtree_component_to_world(w, mesh, pawn, &forward, true));
    CHECK(std::abs(point.x - 100.f) < .0001f && std::abs(point.y - 218.0685476f) < .0001f &&
          std::abs(point.z - 300.f) < .0001f);
    CHECK(std::abs(forward.x) < .0001f && std::abs(forward.y / 1.15f - 1.f) < .0001f &&
          std::abs(forward.z) < .0001f);
}

TEST(w1_tv0046_exact_inventory_class_and_start_fire_veto) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "TV0046NotifyPawn");
    auto* inv = f->make("Engine.InventoryManager", pawn, "TV0046Inventory");
    auto* range = f->make("AliceGame.AliceAnimNotify_NPCRangeFireLauch", nullptr, "TV0046RangeNotify");
    auto* exact = f->make("AliceGame.NPCWeapon_EyePot_Range", pawn, "TV0046RangeWeapon");
    auto* wrong = f->make("AliceGame.NPCWeapon_General_Melee_Sharp1", pawn, "TV0046WrongWeapon");
    CHECK(pawn && inv && range && exact && wrong);
    if (!pawn || !inv || !range || !exact || !wrong) return;
    put(range, "WeaponClass", exact->cls);
    put(range, "RangeAttackSocketIndex", int32_t(0));
    put(exact, "CurrentRangeAttackSocketIndex", int32_t(2));
    put(wrong, "CurrentRangeAttackSocketIndex", int32_t(3));
    put(pawn, "InvManager", inv);
    put(inv, "InventoryChain", wrong);
    CHECK(npc_native_notify(w, pawn, range));
    CHECK_EQ(get<int32_t>(wrong, "CurrentRangeAttackSocketIndex"), 3);
    CHECK_EQ(get<int32_t>(exact, "CurrentRangeAttackSocketIndex"), 2);
    put(inv, "InventoryChain", exact);
    put(inv, "Instigator", pawn);
    put(exact, "Instigator", pawn);
    put(pawn, "Weapon", exact);
    w.set_bool(pawn, "bNoWeaponFiring", true);
    const auto actor_count = w.actors().size();
    const auto error_count = w.event_errors().size();
    CHECK(npc_native_notify(w, pawn, range));
    CHECK_EQ(get<int32_t>(exact, "CurrentRangeAttackSocketIndex"), 0);
    CHECK(w.get_object(pawn, "Weapon") == exact);
    CHECK_EQ(w.actors().size(), actor_count);
    CHECK_EQ(w.event_errors().size(), error_count);
}

TEST(w1_tv0046_eyepot_socket_index_draw_count) {
    static unsigned draws;
    draws = 0;
    const auto rng = +[]() -> uint32_t { ++draws; return 7; };
    CHECK_EQ(npc_random_range_socket(2, 2, rng), 2);
    CHECK_EQ(draws, 0u);
    CHECK_EQ(npc_random_range_socket(2, 4, rng), 3);
    CHECK_EQ(draws, 1u);
}

TEST(w1_tv0030_opcode31_updates_all_matching_live_rows) {
    auto* f = ready();
    if (!f) return;
    auto* pawn = f->make("AliceGame.AliceGameMadcapPawn", nullptr, "TV0030DamageRows");
    CHECK(pawn);
    if (!pawn) return;
    auto* prop = member(pawn->cls, "TakeDamageAnimArray");
    const auto* inner = prop_inner(prop);
    auto* type = prop_struct_type(inner);
    CHECK(type);
    if (!type) return;
    auto* array = reinterpret_cast<ScriptArray*>(pawn->props + prop->offset);
    array_resize(*array, 3, prop_element_stride(inner));
    const auto* strength = member(type, "DmgStrength");
    const auto* anim = member(type, "AnimIndex");
    const auto* rotation = member(type, "DamageRotationRate");
    const auto* knockback = member(type, "bKnockBack");
    const auto* physical = member(type, "bPhysicalAnim");
    CHECK(strength && anim && rotation && knockback && physical);
    if (!(strength && anim && rotation && knockback && physical)) return;
    auto get_row = [&](int i) { return static_cast<uint8_t*>(array->data) + size_t(i)*prop_element_stride(inner); };
    for (int i = 0; i < 3; ++i) {
        auto* bytes = get_row(i);
        bytes[strength->offset] = i < 2 ? 2 : 1;
        put_int(bytes + anim->offset, i == 0 ? 5 : i == 1 ? 8 : 9);
        bool_set(knockback, bytes + knockback->offset, i > 0);
        bool_set(physical, bytes + physical->offset, false);
    }
    npc_set_damage_animation(*f->world, pawn, 2, 12, {10,20,30}, true, true);
    for (int i = 0; i < 2; ++i) {
        const auto* bytes = get_row(i);
        int32_t index;
        Rot3 rate;
        std::memcpy(&index, bytes + anim->offset, sizeof index);
        std::memcpy(&rate, bytes + rotation->offset, sizeof rate);
        CHECK_EQ(index, 12);
        CHECK(rate.pitch == 10 && rate.yaw == 20 && rate.roll == 30);
        CHECK(bool_get(knockback, bytes + knockback->offset));
        CHECK(bool_get(physical, bytes + physical->offset));
    }
    int32_t still_light;
    std::memcpy(&still_light, get_row(2) + anim->offset, sizeof still_light);
    CHECK_EQ(still_light, 9);
    npc_set_damage_animation(*f->world, pawn, 1, -1, {10,20,30}, false, true);
    std::memcpy(&still_light, get_row(2) + anim->offset, sizeof still_light);
    CHECK_EQ(still_light, -1);
    CHECK(!bool_get(knockback, get_row(2) + knockback->offset));
    CHECK(bool_get(physical, get_row(2) + physical->offset));
    std::array<std::vector<uint8_t>, 3> saved;
    for (int i = 0; i < 3; ++i) saved[i].assign(get_row(i), get_row(i) + prop_element_stride(inner));
    npc_set_damage_animation(*f->world, pawn, 255, 44, {10,20,30}, true, false);
    CHECK_EQ(array->num, 3);
    for (int i = 0; i < 3; ++i) CHECK(std::memcmp(saved[i].data(), get_row(i), saved[i].size()) == 0);
}

TEST(w1_tv0030_damage_producer_interruption_and_pending_limit) {
    auto* f = ready();
    if (!f) return;
    auto* pawn = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "TV0030ProducerPawn");
    auto* event = f->make("Engine.SeqEvent_AITakeDamage", nullptr, "TV0030ProducerEvent");
    CHECK(pawn && event);
    if (!pawn || !event) return;
    auto& w = *f->world;
    const bool saved = w.get_bool(w.world_info(), "bNPCBlindOn");
    w.set_bool(w.world_info(), "bNPCBlindOn", false);
    CHECK(!kynapse_damage_notification_allowed(w, pawn, 3));
    CHECK(kynapse_damage_notification_allowed(w, pawn, 2));
    auto* property = member(pawn->cls, "GeneratedEvents");
    CHECK(property);
    if (property) {
        auto* events = reinterpret_cast<ScriptArray*>(pawn->props + property->offset);
        array_resize(*events, 1, sizeof(Object*));
        static_cast<Object**>(events->data)[0] = event;
        CHECK(kynapse_damage_notification_allowed(w, pawn, 3));
    }
    w.set_bool(w.world_info(), "bNPCBlindOn", true);
    CHECK(!kynapse_damage_notification_allowed(w, pawn, 2));
    w.set_bool(w.world_info(), "bNPCBlindOn", saved);
    sphinx::MessageLane lane;
    for (int i = 0; i < 20; ++i) CHECK(lane.post_damage(1, {}, 0));
    CHECK(!lane.post_damage(1, {}, 0));
}

TEST(w1_tv0048_madcap_surface_and_radius_admission) {
    const auto a = radius_surface_ray({100,200,300});
    CHECK(a.start.x == 100.f && a.start.y == 200.f && a.start.z == 270.f);
    CHECK(a.end.x == 100.f && a.end.y == 200.f && a.end.z == 330.f);
    CHECK_EQ(a.flags, 0x2886u);
    const auto z = radius_surface_ray({});
    CHECK(z.start.z == -30.f && z.end.z == 30.f);
    const std::pair<const char*,const char*> surfaces[] = {{nullptr,"ground"},{"brush",nullptr},{"rock","stone"},{"floor","brick"}};
    std::vector<std::string> calls;
    for (const auto& pair : surfaces)
        if (radius_surface_effect_admitted(pair.first != nullptr,pair.second != nullptr))
            calls.push_back(std::string(pair.first)+"/"+pair.second);
    CHECK((calls == std::vector<std::string>{"rock/stone","floor/brick"}));
    struct Row {
        bool valid, owner, npc, allow, collision;
        std::optional<int32_t> melee, radius, damage;
        float cooldown, delta_z, extent, raw;
        int32_t npc_override;
    };
    const Row vectors[] = {
        {true, false, false, true, true, 4, std::nullopt, 12, 0.f, 109.f, 79.f, 12.f, 0}, // M06
        {true, false, false, true, true, 4, std::nullopt, std::nullopt, 0.f, 109.01f, 79.f, 12.f, 0}, // M07
        {true, false, true, true, true, std::nullopt, std::nullopt, 0, 0.f, 0.f, 79.f, 12.f, 0}, // M08
        {true, true, true, true, true, std::nullopt, std::nullopt, std::nullopt, 0.f, 0.f, 79.f, 12.f, 0}, // M09
        {true, false, true, false, true, std::nullopt, std::nullopt, std::nullopt, 0.f, 0.f, 79.f, 12.f, 0}, // M10
        {true, false, false, true, true, 1, 0, std::nullopt, -1.f, 0.f, 79.f, 12.f, 0}, // M11
        {true, false, false, true, true, 0, std::nullopt, std::nullopt, 0.f, 0.f, 79.f, 12.f, 0}, // M12
        {true, false, false, true, false, 1, 1, std::nullopt, 0.001f, 500.f, 0.f, 12.f, 0}, // M13
        {true, false, false, true, false, 1, 1, 12, 0.f, 500.f, 0.f, 12.f, 0}, // M14
        {true, false, true, true, true, std::nullopt, std::nullopt, 12, 0.f, 0.f, 79.f, 12.99f, -1}, // M15

    };
    for (const auto& test : vectors) {
        const bool ok = weapon_radius_target_admitted(test.valid, test.owner, test.npc, !test.npc,
            test.allow, test.melee, test.radius, test.cooldown, test.collision, test.delta_z, test.extent, 30.f);
        CHECK(ok == test.damage.has_value());
        if (ok && test.damage) CHECK_EQ(radius_damage_packet(test.raw,test.npc_override,test.npc),*test.damage);
    }
    const auto active = weapon_radius_tick_plan(.2f,.05f);
    CHECK(active.query && !active.reset && std::abs(active.left-.15f) < .000001f);
    const auto end = weapon_radius_tick_plan(.02f,.025f);
    CHECK(end.query && end.reset && end.left == -1.f);
    const auto off = weapon_radius_tick_plan(0.f,.02f);
    CHECK(!off.query && !off.reset && off.left == 0.f);
}

TEST(w1_tv0048_eyepot_tick_pass_and_query_geometry) {
    struct Row { bool instigator, exploding, continue_range; float left, dt;
                 ProjectilePass lane; bool next_continue; float next_left; };
    const Row vectors[] = {
        {true, false, false, 0.1f, 0.02f, ProjectilePass::Range, false, 0.1f}, // E01
        {true, true, true, 0.1f, 0.02f, ProjectilePass::RangeOnce, false, 0.1f}, // E02
        {true, true, false, 0.1f, 0.02f, ProjectilePass::Radius, false, 0.08f}, // E03
        {true, true, false, 0.01f, 0.02f, ProjectilePass::Radius, false, -1.f}, // E04
        {true, true, false, 0.f, 0.02f, ProjectilePass::None, false, -1.f}, // E05
        {false, true, true, 0.1f, 0.02f, ProjectilePass::None, true, 0.1f}, // E06
        {true, true, false, 0.1f, 0.0f, ProjectilePass::Radius, false, 0.1f}, // E07
        {true, true, false, 5e-05f, 6e-05f, ProjectilePass::None, false, -1e-05f}, // E08
        {true, true, false, -1e-05f, .02f, ProjectilePass::None, false, -1.f},

    };
    for (const auto& test : vectors) {
        const auto actual = projectile_radius_tick_plan(test.instigator,test.exploding,test.continue_range,test.left,test.dt);
        CHECK(actual.pass == test.lane && actual.continuation == test.next_continue);
        CHECK(std::abs(actual.left - test.next_left) < .000001f);
    }
    const auto range = projectile_query_sphere(false,{0,0,100},{100,0,100},50.f,200.f);
    const auto area = projectile_query_sphere(true,{0,0,100},{100,0,100},50.f,200.f);
    CHECK(range.center.x == 50.f && range.center.z == 100.f && range.radius == 100.f);
    CHECK(area.center.x == 100.f && area.center.z == 100.f && area.radius == 200.f);
    CHECK(combat_sphere_overlaps(area, {{300,0,100},{301,0,100},true}));
    CHECK(!combat_sphere_overlaps(area, {{300.01f,0,100},{301,0,100},true}));
}

TEST(w1_projectile_wall_impact_consumes_range_continuation_in_same_tick) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* shooter = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "RangeOnceShooter");
    auto* shot = f->make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "RangeOnceShot");
    auto* tracker_class = f->lk.find_class("AliceGame.AttackActorInfo");
    CHECK(shooter && shot && tracker_class);
    if (!shooter || !shot || !tracker_class) return;
    register_npc_projectile_natives(*f->vm);
    world.set_object(shot, "Instigator", shooter);
    auto* tracker = world.new_subobject(tracker_class, shot, nullptr);
    world.set_object(shot, "RangeAttackActorList", tracker);
    world.set_byte(shot, "Physics", 6);
    world.set_bool(shot, "bCollideWorld", true);
    world.set_bool(shot, "bWaitForEffects", true);
    world.set_float(shot, "RadiusDamageTime", .1f);
    world.set_float(shot, "CheckRadius", 50.f);
    world.set_vec(shot, "Velocity", {4000,0,0});
    const Vec3 origin{40000,40000,40000};
    world.set_vec(shot, "LastLocation", origin);
    world.set_vec(shot, "Location", origin);
    std::string why;
    auto* target = world.spawn(f->lk.find_class("AliceGame.AlicePawn"), nullptr, Name{},
                               {40060,40000,40000}, {}, nullptr, &why);
    CHECK(target);
    if (!target) return;
    put(target, "Health", int32_t(50));
    world.set_bool(target, "bCollideActors", true);
    world.set_byte(target, "PawnDamageCollisionModeFilter", 0);
    // Narrow the target so an endpoint-only sweep would miss it.
    auto* cylinder = get<Object*>(target, "CylinderComponent");
    CHECK(cylinder);
    if (!cylinder) return;
    world.set_float(cylinder, "CollisionRadius", 8.f);
    struct Wall final : GeometryCollisionWorld {
        int impacts = 0;
        bool line_trace(const Vec3& start, const Vec3& end, const Vec3&, SweepHit* hit,
                        const Object*, float, bool, SweepContact, const LineTraceQuery*) override {
            if (start.x != 40000.f || end.x < 40100.f) return false;
            ++impacts;
            if (hit) {
                hit->hit = true;
                hit->source = CollisionSource::Bsp;
                hit->location = {40100,40000,40000};
                hit->normal = {-1,0,0};
            }
            return true;
        }
    } wall;
    const auto errors = world.event_errors().size();
    auto* original = collision_world();
    set_collision_world(&wall);
    tick_npc_projectile(world, shot, .05f);
    set_collision_world(original);
    CHECK_EQ(wall.impacts, 1);
    CHECK_EQ(world.event_errors().size(), errors);
    CHECK(world.get_bool(shot, "bInExplodeDamage"));
    CHECK(!world.get_bool(shot, "bNeedRangeAttackWhenExplode"));
    CHECK(world.get_bool(shot, "bAITouch"));  // only the impact segment reaches the target
    CHECK_EQ(world.get_float(shot, "RadiusDamageLeftTime"), .1f);
    CHECK_EQ(world.get_vec(shot, "LastLocation").x, 40100.f);
    world.destroy(target);
}

TEST(w1_tv0048_eyepot_contact_and_momentum) {
    struct Row { bool npc, owner, ignored, valid, allow_npc, overlap, already_hit; Vec3 source,target,momentum;
                 std::optional<int32_t> amount; };
    const Row vectors[] = {
        {false, false, false, true, true, true, false, {100.f,0.f,100.f}, {90.f,0.f,100.f}, {1.f,0.f,0.f}, 8}, // E11
        {false, false, false, true, true, true, false, {100.f,0.f,100.f}, {190.f,0.f,100.f}, {-1.f,0.f,0.f}, 8}, // E12
        {false, false, false, true, true, true, true, {100.f,0.f,100.f}, {110.f,0.f,100.f}, {0.f,0.f,0.f}, std::nullopt}, // E13
        {true, false, false, true, true, true, false, {100.f,0.f,100.f}, {100.f,0.f,100.f}, {0.f,0.f,0.f}, 0}, // E14
        {true, true, false, true, true, true, false, {100.f,0.f,100.f}, {130.f,0.f,100.f}, {0.f,0.f,0.f}, std::nullopt}, // E15
        {true, false, false, true, false, true, false, {100.f,0.f,100.f}, {130.f,0.f,100.f}, {0.f,0.f,0.f}, std::nullopt}, // E16
        {false, false, false, true, true, false, false, {100.f,0.f,100.f}, {100.f,15.f,100.f}, {0.f,0.f,0.f}, std::nullopt}, // E17

    };
    for (const auto& r : vectors) {
        const bool allowed = projectile_contact_admitted(r.valid,r.ignored,r.owner,r.npc,!r.npc,r.allow_npc,
            combat_tracker_admits(r.already_hit ? std::optional<int32_t>(0) : std::nullopt,0.f),r.overlap);
        CHECK(allowed == r.amount.has_value());
        if (!allowed || !r.amount) continue;
        CHECK_EQ(radius_damage_packet(8.f,0,r.npc),*r.amount);
        const auto m = combat_safe_normal({r.source.x-r.target.x,r.source.y-r.target.y,r.source.z-r.target.z});
        CHECK(m.x == r.momentum.x && m.y == r.momentum.y && m.z == r.momentum.z);
    }
}

TEST(w1_tv0048_explosion_flags_and_absolute_bottom) {
    struct Row { bool wall, pepper, pawn, veto, continuation; float left; };
    const Row explosions[] = {
        {true, false, false, false, false, 0.1f}, // E18
        {true, true, false, false, true, 0.1f}, // E19
        {false, false, true, false, false, 0.1f}, // E20
        {false, false, true, true, false, -1.f}, // E21

    };
    for (const auto& r : explosions) {
        const auto plan = projectile_explosion_plan(r.wall,r.pepper,r.pawn,r.veto,.1f);
        CHECK(plan.continuation == r.continuation && plan.left == r.left);
    }
    struct Bottom {
        float pawn;
        std::optional<float> cylinder;
        float height, expected;
        uint8_t physics;
        float trace_z;
    };
    const Bottom bottoms[] = {
        {220.f, 207.f, 79.f, 128.f, 2, 108.f}, // B01
        {220.f, 207.f, 79.f, 128.f, 4, 108.f}, // B02
        {220.f, 207.f, 79.f, 128.f, 1, 28.f}, // B03
        {220.f, std::nullopt, 0.f, 220.f, 1, 120.f}, // B04
        {220.f, 207.f, 39.5f, 167.5f, 1, 67.5f}, // B05
        {220.f, 207.f, -1.f, 208.f, 0, 108.f}, // B06

    };
    for (const auto& r : bottoms) CHECK_EQ(combat_bottom_height(r.pawn,r.cylinder,r.height),r.expected);

    // Let the cooked decal routine choose its ground gap and pass the
    // resulting segment to the trace spy. The native getter is not mocked.
    auto* f = ready();
    if (!f) return;
    auto& vm = *f->vm;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "TV0048BottomPawn");
    auto* cylinder = f->make("Engine.CylinderComponent", pawn, "TV0048BottomCylinder");
    auto* shot = f->make("AliceGame.EyePotProjectile", nullptr, "TV0048BottomProjectile");
    const char* trace = "Engine.Actor.Trace";
    const auto old_trace = vm.native_of(static_cast<Function*>(f->lk.find(trace, "Function")));
    CHECK(pawn && cylinder && shot && old_trace);
    if (!pawn || !cylinder || !shot || !old_trace) return;
    register_npc_projectile_natives(vm);
    put_bool(shot, "bForceTraceGround", true);
    put(shot, "GroundTraceGapForFlyingPawn", 20.f);
    put(shot, "GroundTraceGapForWalkingPawn", 100.f);
    const Vec3 hit{55,75,180};
    for (const auto& r : bottoms) {
        put(pawn, "Location", Vec3{0,0,r.pawn});
        put(pawn, "Physics", r.physics);
        put(pawn, "CylinderComponent", r.cylinder ? cylinder : nullptr);
        put(cylinder, "Translation", Vec3{0,0,r.cylinder.value_or(r.pawn)-r.pawn});
        put(cylinder, "CollisionHeight", r.height);
        GroundCallerCapture capture;
        ground_caller = &capture;
        vm.register_native(trace, trace_test_ground);
        const bool ok = world.event_parms(shot, "SpawnExplosionDecal", [&](Function* fn, uint8_t* parms) {
            if (const auto* p = member(fn, "TargetActor")) put_object(parms+p->offset, pawn);
            if (const auto* p = member(fn, "HitLocation")) std::memcpy(parms+p->offset, &hit, sizeof hit);
        });
        vm.register_native(trace, old_trace);
        ground_caller = nullptr;
        CHECK(ok);
        CHECK_EQ(capture.traces, 1);
        CHECK(capture.start.x == hit.x && capture.start.y == hit.y && capture.start.z == hit.z);
        CHECK(capture.end.x == hit.x && capture.end.y == hit.y);
        CHECK_EQ(capture.end.z, r.trace_z);
    }
}

TEST(w1_tv0048_madcap_notify_existing_fork_and_retained_rumble_float) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameMadcapPawn",nullptr,"TV0048Madcap");
    auto* inv = f->make("Engine.InventoryManager",pawn,"TV0048Inventory");
    auto* mesh = f->make("Engine.SkeletalMeshComponent",pawn,"TV0048Mesh");
    auto* fork = f->make("AliceGame.NPCWeapon_General_Melee_Sharp1",pawn,"TV0048Fork");
    auto* notify = f->make("AliceGame.AliceAnimNotify_TriggerRadiusDamage",nullptr,"TV0048RadiusNotify");
    CHECK(pawn && inv && mesh && fork && notify);
    if (!pawn || !inv || !mesh || !fork || !notify) return;
    put(pawn,"Mesh",mesh);
    put(pawn,"InvManager",inv);
    put(inv,"Instigator",pawn);
    put(notify,"WeaponClass",fork->cls);
    put(notify,"RadiusDamageValue",12.f);
    put(notify,"RadiusDamageTime",.2f);
    put(notify,"RadiusDamageLength",150.f);
    put_bool(notify,"ActivateOnWeaponHit",true);
    w.set_weapon_hit_rumble_damage(pawn,3.f);
    const auto errors = w.event_errors().size();
    CHECK(npc_native_notify(w,pawn,notify)); // M03: empty inventory
    CHECK(!w.get_bool(fork,"bRadiusAttackCollisionTestActive"));
    CHECK_EQ(w.weapon_hit_rumble_damage(pawn),3.f);
    put(inv,"InventoryChain",fork);
    put(pawn,"Weapon",fork);
    put(fork,"Instigator",pawn);
    put(fork,"RadiusAttackLocation",Vec3{100,200,300});
    CHECK(npc_native_notify(w,pawn,notify)); // M01: active
    CHECK(w.get_bool(pawn,"ActivateRumbleOnWeaponHit"));
    CHECK(w.get_bool(fork,"bRadiusAttackCollisionTestActive"));
    CHECK_EQ(w.weapon_hit_rumble_damage(pawn),12.f);
    CHECK_EQ(w.get_vec(fork,"RadiusAttackLocation").z,300.f);
    put_bool(notify,"ActivateOnWeaponHit",false);
    w.set_weapon_hit_rumble_damage(pawn,3.f);
    CHECK(npc_native_notify(w,pawn,notify)); // M02: retains the old value
    CHECK(!w.get_bool(pawn,"ActivateRumbleOnWeaponHit"));
    CHECK(w.get_bool(fork,"bRadiusAttackCollisionTestActive"));
    CHECK_EQ(w.weapon_hit_rumble_damage(pawn),3.f);
    CHECK_EQ(w.event_errors().size(),errors);
}

namespace {

template <class T>
void tv_add(Object* object, const char* field, const T& value) {
    const auto* property = prop(object, field);
    CHECK(property && property->pk == PropKind::Array);
    if (!property || property->pk != PropKind::Array) return;
    auto& array = *reinterpret_cast<ScriptArray*>(object->props + property->offset);
    const int32_t old_count = array.num;
    const int32_t stride = prop_element_stride(prop_inner(property));
    CHECK_EQ(stride, int32_t(sizeof(T)));
    if (stride != sizeof(T)) return;
    array_resize(array, old_count + 1, stride);
    std::memcpy(static_cast<uint8_t*>(array.data) + size_t(old_count) * stride, &value, sizeof value);
}

Object* tv_material_slot(Object* mesh, const char* field, int32_t slot = 0) {
    const auto array = get<ScriptArray>(mesh, field);
    return slot < array.num ? static_cast<Object* const*>(array.data)[slot] : nullptr;
}

Object* tv0038_physmat(World& world, Object* receiver, const char* caller, Object* first,
                       Object* supplied = nullptr) {
    Object* physical = nullptr;
    CHECK(world.event_parms(receiver, caller, [&](Function* fn, uint8_t* parms) {
        for (const auto* field : fn->own_props) {
            if (!(field->prop_flags & CPF_Parm) || (field->prop_flags & CPF_ReturnParm) ||
                field->pk != PropKind::Object) continue;
            const bool supplied_material = field->ref && field->ref->path() == "Engine.PhysicalMaterial";
            Object* value = supplied_material ? supplied : first;
            std::memcpy(parms + field->offset, &value, sizeof value);
        }
    }, [&](Function* fn, const uint8_t* parms) {
        if (fn->return_prop) std::memcpy(&physical, parms + fn->return_prop->offset, sizeof physical);
    }));
    return physical;
}

}  // namespace

TEST(w1_tv0037_change_material_uses_live_attachment_and_ordered_material_lanes) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameBolterflyPawn", nullptr, "TV37Fly");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TV37Body");
    auto* drop = f->make("AliceGame.AliceGameDropActor", nullptr, "TV37Drop");
    auto* action = f->make("Kynapse.SphinxSequenceEventChangeMaterial", pawn, "TV37Action");
    auto* regular = f->make("Engine.MaterialInstanceConstant", nullptr, "TV37Normal");
    auto* highlight = f->make("Engine.MaterialInstanceTimeVarying", nullptr, "TV37Highlight");
    auto* death = f->make("Engine.MaterialInstanceConstant", nullptr, "TV37Death");
    CHECK(pawn && mesh && drop && action && regular && highlight && death);
    if (!pawn || !mesh || !drop || !action || !regular || !highlight || !death) return;
    const Struct* type = nullptr;
    auto* attachment = grow_row(pawn->props, prop(pawn, "NPCAttachmentComponentsArray"), 4, &type);
    attachment = grow_row(pawn->props, prop(pawn, "NPCAttachmentComponentsArray"), 0, &type);
    put_field(type, attachment, "CurrentAttachmentMeshComponent", mesh);
    const Struct* variant_type = nullptr;
    auto* variant = grow_row(attachment, type->find_prop(names().make("ComponentSkeletalMeshArray")), 0, &variant_type);
    const auto table = [&](const char* name) {
        const Struct* material_type = nullptr;
        auto* material_row = grow_row(variant, variant_type->find_prop(names().make(name)), 0, &material_type);
        const auto* list = material_type->find_prop(names().make("Materails"));
        auto* slots = reinterpret_cast<ScriptArray*>(material_row + list->offset);
        array_resize(*slots, 1, sizeof(Object*));
        return static_cast<Object**>(slots->data);
    };
    auto** highlight_slot = table("LockOnHighlightMaterialArray");
    auto** death_slot = table("DeathMaterialArray");
    tv_add(mesh, "Materials", death);
    tv_add(action, "MatID", int32_t(0));
    tv_add(action, "ChangeMaterial", regular);
    put(action, "ComponentID", int32_t(5));
    put_bool(pawn, "bLockedOn", true);
    npc_change_material(world, nullptr, action);
    CHECK(tv_material_slot(mesh, "Materials") == death);
    put_field(type, attachment, "CurrentDropActor", drop);
    put(pawn, "DrawScale", 1.5f);
    npc_change_material(world, pawn, action);
    CHECK_EQ(get<float>(drop, "DrawScale"), 1.5f);
    CHECK(tv_material_slot(mesh, "Materials") == death);
    put_field(type, attachment, "CurrentDropActor", static_cast<Object*>(nullptr));
    npc_change_material(world, pawn, action);
    CHECK(tv_material_slot(mesh, "Materials") == regular);
    CHECK(tv_material_slot(mesh, "OriginalMaterials") == death);
    CHECK(get_bool(mesh, "bNeedsReattach"));
    put_bool(mesh, "bNeedsReattach", false);
    npc_change_material(world, pawn, action);
    CHECK(!get_bool(mesh, "bNeedsReattach"));

    tv_add(action, "ChangeLockOnHighlightMaterial", static_cast<Object*>(nullptr));
    tv_add(action, "ChangeDeathMaterial", death);
    put_bool(action, "UseDuplicate", true);
    npc_change_material(world, pawn, action);
    CHECK(tv_material_slot(mesh, "Materials") == regular);
    auto* initial_copy = tv_material_slot(mesh, "OriginalMaterials");
    CHECK(initial_copy && initial_copy != regular && get_bool(initial_copy, "bDuplicate"));
    CHECK(*death_slot && *death_slot != death && get_bool(*death_slot, "bDuplicate"));
    CHECK(*highlight_slot == nullptr);
    static_cast<Object**>(get<ScriptArray>(action, "ChangeLockOnHighlightMaterial").data)[0] = highlight;
    const Name glow = names().make("Glow");
    tv_add(action, "TimeVaryParamName", glow);
    npc_change_material(world, pawn, action);
    auto* displayed = tv_material_slot(mesh, "Materials");
    CHECK(displayed && displayed == *highlight_slot && displayed != highlight);
    CHECK_EQ(get<int32_t>(highlight, "DuplicateCount"), 1);
    auto scalars = get<ScriptArray>(displayed, "ScalarParameterValues");
    CHECK_EQ(scalars.num, 1);
    if (scalars.num == 1) {
        const auto* scalar_type = prop_struct_type(prop_inner(prop(displayed, "ScalarParameterValues")));
        const auto* data = static_cast<const uint8_t*>(scalars.data);
        CHECK(get_field<Name>(scalar_type, data, "ParameterName") == glow);
        CHECK_EQ(get_field<float>(scalar_type, data, "StartTime"), float(world.time()));
    }
    CHECK_EQ(get<ScriptArray>(highlight, "ScalarParameterValues").num, 0);
    put_bool(pawn, "bLockedOn", false);
    static_cast<Object**>(get<ScriptArray>(action, "ChangeMaterial").data)[0] = initial_copy;
    npc_change_material(world, pawn, action);
    CHECK(tv_material_slot(mesh, "Materials") == nullptr);
}

TEST(w1_tv0038_pawn_target_returns_the_published_collision_cache) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* receiver = f->make("AliceGame.AliceGameBolterflyPawn", nullptr, "TV38Fly");
    auto* alice = f->make("AliceGame.AlicePawn", nullptr, "TV38Alice");
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "TV38Controller");
    auto* pepper = f->make("AliceGame.EyeStaff", nullptr, "TV38Pepper");
    auto* projectile = f->make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "TV38Projectile");
    CHECK(receiver && alice && controller && pepper && projectile);
    if (!receiver || !alice || !controller || !pepper || !projectile) return;
    put(alice, "Controller", controller);
    put(pepper, "Instigator", alice);
    put(projectile, "WeaponOwner", pepper);
    const Vec3 origin{10, 14, 19};
    const Vec3 aim{100, 200, 320};
    put(receiver, "Location", origin);
    put_struct_member(controller, "TargetNPCSocket", "CollisionSocketLocation", &aim, sizeof aim);
    const auto target = [&](Object* requester, bool alternate, Vec3 expected) {
        Vec3 result{};
        CHECK(world.event_parms(receiver, "GetTargetLocation", [&](Function* fn, uint8_t* parms) {
            for (const auto* field : fn->own_props) {
                if (!(field->prop_flags & CPF_Parm) || field->prop_flags & CPF_ReturnParm) continue;
                if (field->pk == PropKind::Object) std::memcpy(parms + field->offset, &requester, sizeof requester);
                if (field->pk == PropKind::Bool) bool_set(field, parms + field->offset, alternate);
            }
        }, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) std::memcpy(&result, parms + fn->return_prop->offset, sizeof result);
        }));
        CHECK_EQ(result.x, expected.x);
        CHECK_EQ(result.y, expected.y);
        CHECK_EQ(result.z, expected.z);
    };
    target(pepper, false, aim);
    target(projectile, true, aim);
    target(nullptr, false, origin);
    const Vec3 zero{};
    put_struct_member(controller, "TargetNPCSocket", "CollisionSocketLocation", &zero, sizeof zero);
    target(alice, true, zero);
    put(alice, "Controller", static_cast<Object*>(nullptr));
    target(pepper, false, origin);
}

TEST(w1_tv0037_hard_attach_preserves_the_skeletal_base) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameBolterflyPawn", nullptr, "TV37AttachedFly");
    auto* alice = f->make("AliceGame.AlicePawn", nullptr, "TV37BasePawn");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", alice, "TV37BaseMesh");
    CHECK(pawn && alice && mesh);
    if (!pawn || !alice || !mesh) return;
    const auto hard_attach = [&](bool enabled) {
        return world.event_parms(pawn, "SetHardAttach", [&](Function* fn, uint8_t* parms) {
            for (const auto* field : fn->own_props)
                if (field->pk == PropKind::Bool && (field->prop_flags & CPF_Parm))
                    bool_set(field, parms + field->offset, enabled);
        });
    };
    CHECK(hard_attach(true));
    CHECK(get_bool(pawn, "bHardAttach"));
    CHECK(get<Object*>(pawn, "Base") == nullptr);
    const Name bone = names().make("Socket");
    const Vec3 relative{1, 2, 3};
    put(pawn, "Base", alice);
    put(pawn, "BaseSkelComponent", mesh);
    put(pawn, "BaseBoneName", bone);
    put(pawn, "RelativeLocation", relative);
    tv_add(alice, "Attached", pawn);
    CHECK(hard_attach(false));
    CHECK(!get_bool(pawn, "bHardAttach"));
    CHECK(get<Object*>(pawn, "Base") == alice);
    CHECK(get<Object*>(pawn, "BaseSkelComponent") == mesh);
    CHECK(get<Name>(pawn, "BaseBoneName") == bone);
    CHECK_EQ(get<Vec3>(pawn, "RelativeLocation").z, 3.f);
    CHECK_EQ(get<ScriptArray>(alice, "Attached").num, 1);
}

TEST(w1_tv0038_cooked_physical_material_callers_respect_live_overrides) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    auto& world = *f.world;
    auto* query = f.lk.find_class("AliceGame.AlicePhysicalMaterialProperty")->cdo;
    auto* override = f.make("Engine.PhysicalMaterial", nullptr, "TV38Override");
    auto* surface = f.make("Engine.PhysicalMaterial", nullptr, "TV38Surface");
    auto* component = f.make("Engine.StaticMeshComponent", nullptr, "TV38Component");
    auto* breakable = f.make("AliceGame.GameBreakableActor", nullptr, "TV38Shell");
    auto* interp = f.make("Engine.InterpActor", nullptr, "TV38Platform");
    auto* weapon = f.make("AliceGame.VorpalBlade", nullptr, "TV38Blade");
    CHECK(query && override && surface && component && breakable && interp && weapon);
    if (!query || !override || !surface || !component || !breakable || !interp || !weapon) return;
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromStaticMesh", nullptr) == nullptr);
    Object* mesh = nullptr;
    Object* material = nullptr;
    auto* mesh_class = f.lk.find_class("Engine.StaticMesh");
    auto* instance_class = f.lk.find_class("Engine.MaterialInstance");
    for (auto* object : f.lk.objects()) {
        if (!object || !object->is_a(mesh_class)) continue;
        auto* first = static_mesh_first_material(f.lk, object);
        if (first && first->props && first->is_a(instance_class)) {
            mesh = object;
            material = first;
            break;
        }
    }
    CHECK(mesh && material);
    if (!mesh || !material) return;
    put(component, "StaticMesh", mesh);
    put(breakable, "StaticMeshComponent", component);
    put(interp, "StaticMeshComponent", component);
    put(material, "PhysMaterial", surface);
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromStaticMesh", mesh) == surface);
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromBreakableActor", breakable) == surface);
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromInterpActor", interp) == surface);
    CHECK(tv0038_physmat(world, weapon, "GetWeaponHitPhysMat", breakable, override) == override);
    CHECK(tv0038_physmat(world, weapon, "GetWeaponHitPhysMat", breakable) == surface);
    put(component, "PhysMaterialOverride", override);
    put(component, "StaticMesh", static_cast<Object*>(nullptr));
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromBreakableActor", breakable) == override);
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromInterpActor", interp) == override);
    auto* parent = f.make("Engine.Material", nullptr, "TV38MaterialParent");
    auto* default_material = f.make("Engine.Material", nullptr, "TV38DefaultMaterial");
    auto* engine = world.game_engine();
    CHECK(parent && default_material && engine);
    if (!parent || !default_material || !engine) return;
    put(parent, "PhysMaterial", surface);
    put(default_material, "PhysMaterial", override);
    put(engine, "DefaultMaterial", default_material);
    put(material, "PhysMaterial", static_cast<Object*>(nullptr));
    put(material, "Parent", parent);
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromStaticMesh", mesh) == surface);
    put(material, "Parent", static_cast<Object*>(nullptr));
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromStaticMesh", mesh) == nullptr);
    put_bool(material, "ReentrantFlag", true);
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromStaticMesh", mesh) == override);
    CHECK(get_bool(material, "ReentrantFlag"));
    put_bool(material, "ReentrantFlag", false);
    put(material, "Parent", material);
    CHECK(tv0038_physmat(world, query, "GetPhysMatFromStaticMesh", mesh) == override);
    CHECK(!get_bool(material, "ReentrantFlag"));
}

namespace {

void far_move_test(World& world, Object* pawn, const Vec3& destination, bool no_check) {
    CHECK(world.event_parms(pawn, "FarMoveSetLocation", [&](Function* fn, uint8_t* parms) {
        const auto* location = fn->find_prop(names().make("SetLocation"));
        const auto* check = fn->find_prop(names().make("bNoCheck"));
        CHECK(location && check);
        if (location && check) {
            std::memcpy(parms + location->offset, &destination, sizeof destination);
            bool_set(check, parms + check->offset, no_check);
        }
    }));
}

void check_far_move_location(World& world, Object* actor, Vec3 expected) {
    const auto location = world.get_vec(actor, "Location");
    CHECK_EQ(location.x, expected.x);
    CHECK_EQ(location.y, expected.y);
    CHECK_EQ(location.z, expected.z);
}

class FarMoveTestCollision : public GeometryCollisionWorld {
public:
    mutable int fits = 0;
    int traces = 0;
    float blocked_at_and_above = 30000.f;

    bool point_check(const Vec3& location, const Vec3& extent, SweepHit* hit,
                     bool complex, const CollisionActorFilter* filter) const override {
        ++fits;
        return location.z >= blocked_at_and_above ||
               GeometryCollisionWorld::point_check(location, extent, hit, complex, filter);
    }

    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent,
                    SweepHit* hit, const Object* component, float normal, bool cull,
                    SweepContact contact, const LineTraceQuery* query) override {
        ++traces;
        return GeometryCollisionWorld::line_trace(start, end, extent, hit, component, normal,
                                                 cull, contact, query);
    }
};

}  // namespace

TEST(w1_tv0039_pad_location_correction_preserves_flight_and_moves_based_actors) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "PadCorrectionPawn");
    auto* old_base = f->make("AliceGame.JumpPadGrowing", nullptr, "PadCorrectionOldBase");
    auto* child = f->make("Engine.Trigger", nullptr, "PadCorrectionChild");
    CHECK(pawn && old_base && child);
    if (!pawn || !old_base || !child) return;
    const Vec3 before{-148322.f, -92286.f, -130700.f};
    const Vec3 after{-148329.f, before.y, before.z};
    world.set_vec(pawn, "Location", before);
    world.set_vec(pawn, "Velocity", {25, 30, 1650});
    world.set_vec(pawn, "Acceleration", {10, -5, 0});
    world.set_vec(pawn, "Floor", {1, 0, 0});
    world.set_rot(pawn, "Rotation", {15, 20, 25});
    world.set_byte(pawn, "Physics", 17);
    world.set_bool(pawn, "bCollideWorld", true);
    world.set_bool(pawn, "bCollideActors", true);
    world.set_bool(pawn, "bMovable", true);
    world.set_bool(child, "bMovable", true);
    world.set_object(pawn, "Base", old_base);
    world.set_object(child, "Base", pawn);
    tv_add(old_base, "Attached", pawn);
    tv_add(pawn, "Attached", child);
    world.set_vec(child, "Location", {before.x, before.y + 1, before.z + 2});

    FarMoveTestCollision collision;
    collision.geometry.add_box({after.x, after.y, after.z}, {100, 100, 100});
    collision.geometry.finalize();
    auto* previous = movement_collision();
    set_collision_world(&collision);
    far_move_test(world, pawn, after, true);
    set_collision_world(previous);

    check_far_move_location(world, pawn, after);
    check_far_move_location(world, child, {after.x, after.y + 1, after.z + 2});
    CHECK_EQ(get<ScriptArray>(old_base, "Attached").num, 0);
    CHECK(world.get_object(child, "Base") == pawn);
    CHECK(world.get_object(pawn, "Base") == nullptr);
    CHECK(world.get_bool(pawn, "bJustTeleported"));
    CHECK_EQ(world.get_vec(pawn, "Floor").z, 1.f);
    CHECK_EQ(world.get_vec(pawn, "Velocity").x, 25.f);
    CHECK_EQ(world.get_vec(pawn, "Velocity").y, 30.f);
    CHECK_EQ(world.get_vec(pawn, "Velocity").z, 1650.f);
    CHECK_EQ(world.get_vec(pawn, "Acceleration").x, 10.f);
    CHECK_EQ(world.get_rot(pawn, "Rotation").yaw, 20);
    CHECK_EQ(world.get_byte(pawn, "Physics"), 17);
    CHECK_EQ(collision.fits, 0);
    CHECK_EQ(collision.traces, 0);

    world.set_bool(pawn, "bJustTeleported", false);
    far_move_test(world, pawn, after, true);
    CHECK(world.get_bool(pawn, "bJustTeleported"));
    const bool begun = world.get_bool(world.world_info(), "bBegunPlay");
    world.set_bool(world.world_info(), "bBegunPlay", true);
    world.set_bool(pawn, "bMovable", false);
    world.set_bool(pawn, "bJustTeleported", false);
    far_move_test(world, pawn, before, true);
    world.set_bool(world.world_info(), "bBegunPlay", begun);
    check_far_move_location(world, pawn, after);
    CHECK(!world.get_bool(pawn, "bJustTeleported"));
}

TEST(w1_tv0039_checked_fit_and_destination_only_touch) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    const auto spawn = [&](const char* class_path, Vec3 position) {
        return world.spawn(f->lk.find_class(class_path), nullptr, {}, position, {}, nullptr, nullptr);
    };
    auto* pawn = spawn("AliceGame.AlicePawn", {0, 0, 10000});
    auto* old = spawn("Engine.Trigger", {0, 0, 10000});
    auto* middle = spawn("Engine.Trigger", {300, 0, 10000});
    auto* next = spawn("Engine.Trigger", {600, 0, 10000});
    CHECK(pawn && old && middle && next);
    if (!pawn || !old || !middle || !next) return;
    for (auto* object : {pawn, old, middle, next}) world.set_bool(object, "bCollideActors", true);
    world.set_bool(pawn, "bMovable", true);
    actor_refresh_destination_touches(world, pawn);
    const auto touching = [](Object* source, Object* other) {
        const auto members = get<ScriptArray>(source, "Touching");
        const auto* values = static_cast<Object* const*>(members.data);
        for (int32_t i = 0; i < members.num; ++i)
            if (values[i] == other) return true;
        return false;
    };
    CHECK(touching(pawn, old));
    CHECK(touching(old, pawn));
    far_move_test(world, pawn, {600, 0, 10000}, true);
    CHECK(!touching(pawn, old));
    CHECK(!touching(old, pawn));
    CHECK(!touching(middle, pawn));
    CHECK(touching(next, pawn));
    CHECK(touching(pawn, next));
    world.set_bool(pawn, "bCollideActors", false);
    far_move_test(world, pawn, {0, 0, 10000}, true);
    CHECK(!touching(old, pawn));
    CHECK(touching(next, pawn));

    const auto extent = actor_shape(world, pawn).half_extent;
    CHECK(extent.z > 2.f);
    const Vec3 target{10, 0, 20000};
    FarMoveTestCollision collision;
    collision.geometry.add_box({10, 0, target.z - extent.z - 10.f}, {250, 250, 11.f});
    collision.blocked_at_and_above = 25000.f;
    collision.geometry.finalize();
    auto* previous = movement_collision();
    set_collision_world(&collision);
    world.set_bool(pawn, "bCollideWorld", true);
    world.set_bool(pawn, "bJustTeleported", false);
    far_move_test(world, pawn, target, false);
    CHECK(world.get_bool(pawn, "bJustTeleported"));
    CHECK(collision.fits > 0);
    CHECK(collision.traces > 0);
    CHECK(world.get_vec(pawn, "Location").z > target.z);
    const auto adjusted = world.get_vec(pawn, "Location");
    world.set_bool(pawn, "bJustTeleported", false);
    far_move_test(world, pawn, {10, 0, 25000}, false);
    check_far_move_location(world, pawn, adjusted);
    CHECK(!world.get_bool(pawn, "bJustTeleported"));
    set_collision_world(previous);

    world.destroy(next);
    world.destroy(middle);
    world.destroy(old);
    world.destroy(pawn);
}

TEST(w1_tv0039_checked_encroachment_veto_keeps_current_pose) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    const Vec3 start{2, 0, 25000};
    const Vec3 destination{600, 0, 25000};
    auto* type = f->lk.find_class("AliceGame.AlicePawn");
    auto* pawn = world.spawn(type, nullptr, {}, start, {}, nullptr, nullptr);
    auto* blocker = world.spawn(type, nullptr, {}, destination, {}, nullptr, nullptr);
    auto* veto = pawn ? f->vm->find_function(pawn, names().make("EncroachingOn")) : nullptr;
    CHECK(pawn && blocker && veto && veto->return_prop);
    if (!pawn || !blocker || !veto || !veto->return_prop) return;
    for (auto* object : {pawn, blocker}) {
        world.set_bool(object, "bCollideActors", true);
        world.set_bool(object, "bBlockActors", true);
        world.set_bool(object, "bMovable", true);
        if (auto* component = get<Object*>(object, "CollisionComponent")) {
            world.set_bool(component, "CollideActors", true);
            world.set_bool(component, "BlockActors", true);
            world.set_bool(component, "BlockNonZeroExtent", true);
        }
    }
    world.set_bool(pawn, "bNoEncroachCheck", false);
    world.set_bool(pawn, "bCollideWorld", false);
    world.set_bool(pawn, "bCollideWhenPlacing", false);
    world.set_bool(pawn, "bJustTeleported", false);
    const auto flags = veto->func_flags;
    CHECK(f->vm->register_native(veto->path(), [](Vm& vm, Frame& frame, Object* self, uint8_t* result) {
        (void)vm.get_object(frame);
        vm.finish(frame);
        vm.world->set_vec(self, "Location", {700, 0, 25000});
        const int32_t blocked = 1;
        if (result) std::memcpy(result, &blocked, sizeof blocked);
    }));
    veto->func_flags |= FUNC_Native;
    auto script = std::move(veto->script);
    veto->script.clear();
    far_move_test(world, pawn, destination, false);
    veto->script = std::move(script);
    veto->func_flags = flags;
    check_far_move_location(world, pawn, start);
    CHECK(!world.get_bool(pawn, "bJustTeleported"));
    world.destroy(blocker);
    world.destroy(pawn);
}

TEST(w1_tv0039_cooked_player_move_compares_x_and_runs_float_input_tail) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    register_audio_natives(*f->vm, world);
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "PadStatePawn");
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "PadStateController");
    auto* input = f->make("AliceGame.AlicePlayerInput", controller, "PadStateInput");
    auto* move = static_cast<Function*>(f->lk.find("AliceGame.AlicePlayerController.PlayerJumpPad.PlayerMove"));
    CHECK(pawn && controller && input && move);
    if (!pawn || !controller || !input || !move) return;

    world.set_object(controller, "Pawn", pawn);
    world.set_object(controller, "MyAlicePawn", pawn);
    world.set_object(controller, "PlayerInput", input);
    world.set_float(controller, "AliceShadowModePos_X", 5.f);
    world.set_float(input, "aUp", 0.75f);
    world.set_bool(pawn, "bMovable", true);
    world.set_bool(pawn, "bFloatDown", true);
    world.set_byte(pawn, "Physics", 17);
    world.set_vec(pawn, "Velocity", {0, 0, 0});
    std::vector<uint8_t> parms(size_t(std::max(move->props_size, 1)));
    const auto* dt = move->find_prop(names().make("DeltaTime"));
    CHECK(dt);
    if (!dt) return;
    const float step = 1.f / 30.f;
    const auto run = [&] {
        std::fill(parms.begin(), parms.end(), 0);
        std::memcpy(parms.data() + dt->offset, &step, sizeof step);
        try {
            f->vm->call(controller, move, parms.data());
        } catch (const VmError& error) {
            std::printf("    Pad PlayerMove: %s\n", error.message.c_str());
            CHECK(false);
        }
    };
    world.set_vec(pawn, "Location", {5, -12, 42});
    world.set_bool(pawn, "bJustTeleported", false);
    run();
    CHECK(!world.get_bool(pawn, "bJustTeleported"));
    check_far_move_location(world, pawn, {5, -12, 42});
    CHECK_EQ(world.get_float(controller, "InputaUp"), 0.75f);
    CHECK_EQ(world.get_byte(pawn, "Physics"), 17);

    world.set_vec(pawn, "Location", {5.000001f, -12, 42});
    run();
    CHECK(world.get_bool(pawn, "bJustTeleported"));
    check_far_move_location(world, pawn, {5, -12, 42});
    CHECK_EQ(world.get_float(controller, "InputaUp"), 0.75f);
    CHECK_EQ(world.get_byte(pawn, "Physics"), 17);

    world.set_bool(pawn, "bFloatDown", false);
    world.set_vec(pawn, "Velocity", {0, 0, -1});
    run();
    CHECK_EQ(world.get_byte(pawn, "Physics"), 2);
    world.set_bool(pawn, "bFloatDown", true);
    world.set_vec(pawn, "Velocity", {0, 0, -1});
    run();
    const auto* state = f->vm->current_state_frame(controller);
    CHECK(state && state->state && state->state->name == names().make("PlayerFloat"));
}

TEST(w1_tv0041_pressed_keys_preserve_levels_and_exact_names) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* input = f->make("AliceGame.AlicePlayerInput", nullptr, "JumpPadKeyInput");
    CHECK(input);
    if (!input) return;
    const Name jump = names().make("XboxTypeS_A");
    const auto query = [&] {
        bool pressed = false;
        CHECK(world.event_parms(input, "IsKeyPressed", [&](Function* fn, uint8_t* parms) {
            if (const auto* key = fn->find_prop(names().make("KeyName"))) put_name(parms + key->offset, jump);
        }, [&](Function* fn, const uint8_t* parms) {
            if (const auto* field = fn->return_prop) pressed = bool_get(field, parms + field->offset);
        }));
        return pressed;
    };
    CHECK(!query());
    CHECK(update_input_key_level(input, jump, InputKeyEvent::Pressed));
    CHECK(query());
    CHECK(!update_input_key_level(input, jump, InputKeyEvent::Pressed));
    CHECK(update_input_key_level(input, jump, InputKeyEvent::Repeat));
    CHECK(query());
    CHECK_EQ(get<ScriptArray>(input, "PressedKeys").num, 1);
    CHECK(update_input_key_level(input, jump, InputKeyEvent::Released));
    CHECK(!query());
    CHECK_EQ(get<ScriptArray>(input, "PressedKeys").num, 0);
    Name suffixed = jump;
    suffixed.number = 1;
    CHECK(update_input_key_level(input, suffixed, InputKeyEvent::Pressed));
    CHECK(!query());
    CHECK(input_key_is_down(input, suffixed));
}

TEST(w1_tv0041_first_negative_special_tick_calls_cooked_play_fall) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    register_audio_natives(*f->vm, world);
    register_anim_natives(*f->vm, world);
    if (!world.kismet()) register_kismet_natives(*f->vm, world, false);
    const Name jump = names().make("XboxTypeS_A");
    for (const bool held : {false, true}) {
        auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "JumpPadApexPawn");
        auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "JumpPadApexController");
        auto* input = f->make("AliceGame.AlicePlayerInput", controller, "JumpPadApexInput");
        auto* pad_move = f->make("AliceGame.ASM_JumpPadPhysics", pawn, "JumpPadApexSpecialMove");
        auto* jump_start = f->make("AliceGame.ASM_JumpStart", pawn, "JumpPadApexJumpStart");
        CHECK(pawn && controller && input && pad_move && jump_start);
        if (!pawn || !controller || !input || !pad_move || !jump_start) return;
        put(pawn, "Mesh", static_cast<Object*>(nullptr));
        world.set_object(controller, "Pawn", pawn);
        world.set_object(controller, "MyAlicePawn", pawn);
        world.set_object(controller, "PlayerInput", input);
        world.set_object(pawn, "Controller", controller);
        world.set_object(pad_move, "PawnOwner", pawn);
        world.set_object(pad_move, "PCOwner", controller);
        world.set_object(jump_start, "PawnOwner", pawn);
        world.set_object(jump_start, "PCOwner", controller);

        const auto* moves = prop(pawn, "SpecialMoves");
        CHECK(moves && moves->pk == PropKind::Array);
        if (!moves || moves->pk != PropKind::Array) return;
        auto& move_list = *reinterpret_cast<ScriptArray*>(pawn->props + moves->offset);
        array_resize(move_list, 51, sizeof(Object*));
        static_cast<Object**>(move_list.data)[3] = jump_start;
        static_cast<Object**>(move_list.data)[50] = pad_move;
        world.set_byte(pawn, "SpecialMove", 50);
        world.set_byte(pawn, "Physics", 2);
        // Keep this test's input branch independent of the camera fixture.
        world.set_bool(controller, "bShrinkingModeActive", true);
        world.set_bool(controller, "bPressedJump", true);
        auto* pad_state = static_cast<State*>(f->lk.find("AliceGame.AlicePlayerController.PlayerJumpPad", "State"));
        CHECK(pad_state);
        if (!pad_state) return;
        auto& state = f->vm->state_of(controller);
        state.state = pad_state;
        state.node = pad_state;
        if (held) CHECK(update_input_key_level(input, jump, InputKeyEvent::Pressed));

        const auto in_state = [&](const char* name) {
            const auto* frame = f->vm->current_state_frame(controller);
            return frame && frame->state && frame->state->name == names().make(name);
        };
        CHECK(in_state("PlayerJumpPad"));
        world.set_byte(pawn, "CurrentJumpStatus", 1);
        world.set_vec(pawn, "Velocity", {80, -24, -16});
        tick_alice_special_move(world, pawn, 1.f / 30.f);
        CHECK(in_state("PlayerJumpPad"));
        world.set_byte(pawn, "CurrentJumpStatus", 2);
        world.set_bool(pawn, "bJumpPadHeightestPositionKeep", held);
        for (const float z : {24.f, 0.f}) {
            world.set_vec(pawn, "Velocity", {80, -24, z});
            tick_alice_special_move(world, pawn, 1.f / 30.f);
            CHECK(in_state("PlayerJumpPad"));
            CHECK_EQ(world.get_byte(pawn, "SpecialMove"), 50);
        }
        world.set_vec(pawn, "Velocity", {80, -24, -16});
        CHECK(in_state("PlayerJumpPad"));
        tick_alice_special_move(world, pawn, 1.f / 30.f);
        if (!in_state(held ? "PlayerFloat" : "PlayerWalking"))
            for (const auto& issue : world.event_errors()) std::printf("    Apex fixture: %s\n", issue.first.c_str());
        CHECK(in_state(held ? "PlayerFloat" : "PlayerWalking"));
        CHECK_EQ(world.get_byte(pawn, "Physics"), held ? 17 : 2);
        CHECK_EQ(world.get_bool(pawn, "bFloatDown"), held);
        CHECK(!world.get_bool(pawn, "bJumpPadHeightestPositionKeep"));
        if (held) {
            const auto velocity = world.get_vec(pawn, "Velocity");
            CHECK_EQ(velocity.x, 40.f);
            CHECK_EQ(velocity.y, -12.f);
            CHECK_EQ(velocity.z, -16.f);
        }
    }
}

TEST(w1_tv0041_float_apex_holds_displacement_and_keeps_candidate_velocity) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "FloatApexMovementPawn");
    CHECK(pawn);
    if (!pawn) return;
    auto* collision = movement_collision();
    set_collision_world(nullptr);
    auto* info = world.world_info();
    const float gravity = world.get_float(info, "WorldGravityZ");
    world.set_float(info, "WorldGravityZ", -320.f);
    world.set_object(pawn, "PhysicsVolume", nullptr);
    world.set_byte(pawn, "Physics", PHYS_Float);
    world.set_byte(pawn, "SpecialMove", 50);
    world.set_byte(pawn, "CurrentJumpStatus", 2);
    world.set_bool(pawn, "bJumpPadHeightestPositionKeep", true);
    world.set_vec(pawn, "Acceleration", {});
    world.set_vec(pawn, "Location", {10, 20, 42});
    world.set_vec(pawn, "Velocity", {4, 0, 0});
    CHECK_EQ(tick_pawn(world, pawn, 0.05f), 0.f);
    check_far_move_location(world, pawn, {10, 20, 42});
    CHECK_EQ(world.get_vec(pawn, "Velocity").z, -16.f);
    CHECK_EQ(world.get_byte(pawn, "SpecialMove"), 50);
    CHECK(world.get_bool(pawn, "bJumpPadHeightestPositionKeep"));

    world.set_vec(pawn, "Velocity", {4, 0, 16});
    CHECK_NEAR(tick_pawn(world, pawn, 0.05f), 0.2f, 1e-5f);
    CHECK_NEAR(world.get_vec(pawn, "Location").x, 10.2f, 1e-5f);
    CHECK_EQ(world.get_vec(pawn, "Velocity").z, -16.f);
    world.set_float(info, "WorldGravityZ", gravity);
    set_collision_world(collision);
    forget_pawn_movement(pawn);
}

TEST(w1_tv0042_cin122_terrain_reaches_the_trigger_below_the_exclusion_brush) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) {
        amrtest::skip("VoT_06 level package directory is not configured");
        return;
    }
    constexpr char terrain_name[] = "Chapter1_W1_VoT_06";
    std::string error;
    auto terrain = Package::load_file(std::string(dir) + "/" + terrain_name + ".upk", &error);
    auto cinematic = Package::load_file(std::string(dir) + "/Chapter1_W1_Cin_122.upk", &error);
    CHECK(terrain && cinematic);
    if (!terrain || !cinematic) return;
    const auto* terrain_package = terrain.get();
    const auto* cinematic_package = cinematic.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(terrain), std::move(cinematic)));
    if (!fixture.ok) return;
    auto* trigger = fixture.lk.resolve(cinematic_package, 234);
    auto* cylinder = fixture.lk.resolve(cinematic_package, 25);
    auto* terrain_actor = fixture.lk.resolve(terrain_package, 1978);
    CHECK(trigger && cylinder && terrain_actor);
    if (!trigger || !cylinder || !terrain_actor) return;
    const auto center = fixture.world->get_vec(trigger, "Location");
    const float radius = get<float>(cylinder, "CollisionRadius");
    const float height = get<float>(cylinder, "CollisionHeight");
    CHECK_EQ(radius, 786.875f);
    CHECK_EQ(height, 254.0625f);
    constexpr float pawn_half_height = 79.f;
    CHECK(-130193.f - pawn_half_height > center.z + height);

    char path[] = "/tmp/amr-tv0042-terrain-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    CollisionGeometry packer, geometry;
    const std::vector<std::string> sources{terrain_name};
    const std::vector<uint8_t> key(32, 42);
    const bool built = packer.cook_level_instanced(path, fixture.lk, terrain_name, key, sources, &error) &&
                       geometry.load_level_cooked(path, fixture.lk, key, sources, &error, 3);
    unlink(path);
    if (!built) std::puts(error.c_str());
    CHECK(built);
    if (!built) return;
    const CollisionActorFilter terrain_only = [terrain_actor](const Object* actor) { return actor == terrain_actor; };
    LineTraceQuery query;
    query.filter = &terrain_only;
    struct Sample { float x, y, low, high; bool overlaps_trigger; };
    for (const Sample& sample : std::array<Sample, 6>{{
        {-146800.f, -99700.f, -131514.567f, -131513.897f, false},
        {-147250.f, -100400.f, -131461.156f, -131460.950f, false},
        {-147600.f, -100750.f, -131398.344f, -131391.142f, false},
        {-147950.f, -100900.f, -131386.002f, -131385.943f, true},
        {-148200.f, -101050.f, -131423.498f, -131418.390f, true},
        {-148635.578f, -101236.234f, -131403.164f, -131403.160f, true},
    }}) {
        const auto ground = geometry.line_trace({sample.x, sample.y, -130272.f},
                                                {sample.x, sample.y, -132000.f}, {},
                                                nullptr, 0.f, true, SweepContact::Blocking, nullptr, &query);
        CHECK(ground.actor == terrain_actor);
        CHECK(ground.location.z >= sample.low - 0.02f && ground.location.z <= sample.high + 0.02f);
        const float dx = center.x - sample.x;
        const float dy = center.y - sample.y;
        const bool overlap = dx * dx + dy * dy <= radius * radius &&
            std::fabs(ground.location.z + pawn_half_height - center.z) <= height + pawn_half_height;
        CHECK_EQ(overlap, sample.overlaps_trigger);
    }
}

TEST(w1_tv0042_float_integrates_dry_volume_zone_velocity_and_live_glide_bounds) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "FloatPhysicsPawn");
    auto* volume = f->make("Engine.GravityVolume", nullptr, "FloatPhysicsVolume");
    CHECK(pawn && volume);
    if (!pawn || !volume) return;
    auto* previous = collision_world();
    set_collision_world(nullptr);
    put<int32_t>(pawn, "Health", 100);
    world.set_float(pawn, "FloatDownGravityZ", -375.f);
    world.set_float(pawn, "GlideDownGravityZ", -150.f);
    world.set_float(pawn, "MaxFloatBoundSpeed", 500.f);
    world.set_float(pawn, "MinFloatBoundSpeed", 80.f);
    world.set_float(volume, "GravityZ", -750.f);
    world.set_float(volume, "TerminalVelocity", 3500.f);
    world.set_object(pawn, "PhysicsVolume", volume);

    const auto seed = [&](Vec3 loc, Vec3 vel, Vec3 acceleration = {}, Vec3 zone = {}) {
        world.set_byte(pawn, "Physics", PHYS_Float);
        world.set_vec(pawn, "Location", loc);
        world.set_vec(pawn, "Velocity", vel);
        world.set_vec(pawn, "Acceleration", acceleration);
        world.set_vec(volume, "ZoneVelocity", zone);
    };
    const auto check_vector = [](Vec3 value, Vec3 expected, float tolerance = 0.001f) {
        CHECK_NEAR(value.x, expected.x, tolerance);
        CHECK_NEAR(value.y, expected.y, tolerance);
        CHECK_NEAR(value.z, expected.z, tolerance);
    };
    const Vec3 far_start{-145790.438f, -95101.5156f, -128408.148f};
    seed(far_start, {0, 0, -375});
    tick_pawn(world, pawn, 1.f / 60.f);
    check_vector(world.get_vec(pawn, "Location"), {-145790.438f, -95101.5156f, -128414.398f});
    CHECK_EQ(pawn_movement_info(pawn).landings, 0);

    seed(far_start, {0, 0, -375});
    world.set_bool(pawn, "bJumpPadHeightestPositionKeep", true);
    CHECK_EQ(tick_pawn(world, pawn, 1.f / 60.f), 0.f);
    check_vector(world.get_vec(pawn, "Location"), far_start);
    CHECK_EQ(world.get_vec(pawn, "Velocity").z, -387.5f);
    world.set_bool(pawn, "bJumpPadHeightestPositionKeep", false);

    seed({}, {0, 0, -375});
    tick_pawn(world, pawn, 0.1f);
    check_vector(world.get_vec(pawn, "Location"), {0, 0, -37.5f});
    seed({}, {0, 0, -375});
    tick_pawn(world, pawn, 0.1f, 7);
    check_vector(world.get_vec(pawn, "Location"), {0, 0, -18.75f});
    CHECK_EQ(tick_pawn(world, pawn, 0.05f, 8), 0.f);

    seed({}, {100, 0, -200}, {1, 0, 0}, {0, 30, 0});
    tick_pawn(world, pawn, 0.02f);
    check_vector(world.get_vec(pawn, "Location"), {2.0004f, 0.6f, -4.3f});
    check_vector(world.get_vec(pawn, "Velocity"), {100.04f, 60.f, -230.f});
    check_vector(world.get_vec(pawn, "Acceleration"), {1, 0, 0});

    seed({}, {600, 800, -375});
    tick_pawn(world, pawn, 0.02f);
    check_vector(world.get_vec(pawn, "Velocity"), {300, 400, -375});
    seed({}, {29.99f, 40, -375}, {0.5f, 0, 0});
    tick_pawn(world, pawn, 0.02f);
    check_vector(world.get_vec(pawn, "Velocity"), {48, 64, -375});
    seed({}, {0, 0, -375});
    tick_pawn(world, pawn, 0.02f);
    check_vector(world.get_vec(pawn, "Velocity"), {0, 0, -375});

    seed({}, {0, 0, -200});
    world.set_byte(pawn, "GlideType", 1);
    tick_pawn(world, pawn, 0.02f);
    check_vector(world.get_vec(pawn, "Velocity"), {0, 0, -150});
    seed({}, {0, 0, -200});
    world.set_byte(pawn, "GlideType", 2);
    world.set_float(volume, "TerminalVelocity", 110.f);
    tick_pawn(world, pawn, 0.02f);
    check_vector(world.get_vec(pawn, "Location"), {0, 0, -4.3f});
    check_vector(world.get_vec(pawn, "Velocity"), {0, 0, -110});
    set_collision_world(previous);
    forget_pawn_movement(pawn);
}

TEST(w1_tv0042_float_controller_uses_strict_cooked_acceleration_and_speed_thresholds) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "FloatThrottlePawn");
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "FloatThrottleController");
    auto* input = f->make("AliceGame.AlicePlayerInput", nullptr, "FloatThrottleInput");
    auto* camera = f->make("Engine.Camera", nullptr, "FloatThrottleCamera");
    auto* state = static_cast<State*>(f->lk.find("AliceGame.AlicePlayerController.PlayerFloat", "State"));
    CHECK(pawn && controller && input && camera && state);
    if (!pawn || !controller || !input || !camera || !state) return;
    world.set_object(pawn, "Controller", controller);
    world.set_object(controller, "Pawn", pawn);
    world.set_object(controller, "MyAlicePawn", pawn);
    world.set_object(controller, "PlayerInput", input);
    world.set_object(controller, "PlayerCamera", camera);
    world.set_byte(pawn, "ArcheTypeID", 1);
    world.set_rot(pawn, "Rotation", {});
    world.set_float(pawn, "FloatDownGravityZ", -375.f);
    world.set_float(input, "RawJoyRight", 0.f);
    auto& frame = f->vm->state_of(controller);
    frame.state = state;
    frame.node = state;
    CHECK(world.get_object(controller, "Pawn") == pawn);
    CHECK(world.get_object(controller, "MyAlicePawn") == pawn);
    CHECK(world.get_object(controller, "PlayerCamera") == camera);
    auto* update = f->vm->find_function(controller, names().make("UpdateAccel"));
    CHECK(update && update->outer == state);

    const auto test = [&](float acceleration_magnitude, Vec3 initial, Vec3 expected) {
        // The cooked forward helper scales this archetype's RawJoyUp by 180.
        // TV-0042 supplies the resulting acceleration magnitude.
        world.set_float(input, "RawJoyUp", acceleration_magnitude / 180.f);
        world.set_vec(pawn, "Velocity", initial);
        Vec3 acceleration;
        CHECK(world.event_parms(controller, "UpdateAccel", [](Function* fn, uint8_t* parms) {
            const float dt = 0.01f;
            auto* time = fn->find_prop(names().make("DeltaTime"));
            CHECK(time);
            if (time) std::memcpy(parms + time->offset, &dt, sizeof dt);
        }, [&](Function* fn, const uint8_t* parms) {
            const auto* out = fn->find_prop(names().make("vAccel"));
            CHECK(out);
            if (out) std::memcpy(&acceleration, parms + out->offset, sizeof acceleration);
        }));
        const auto velocity = world.get_vec(pawn, "Velocity");
        CHECK_NEAR(acceleration.x, acceleration_magnitude, 0.001f);
        CHECK_NEAR(velocity.x, expected.x, 0.001f);
        CHECK_NEAR(velocity.y, expected.y, 0.001f);
        CHECK_NEAR(velocity.z, expected.z, 0.001f);
    };
    test(0.5f, {10, 0, -80}, {9.9f, 0, -375});
    test(0.5f, {400, 0, -80}, {396, 0, -79.2f});
    test(1.f, {0, 0, -80}, {0, 0, -80});
}

TEST(w1_tv0042_float_dispatches_cooked_landing_or_slides_from_a_wall) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "FloatContactPawn");
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "FloatContactController");
    auto* pad = f->make("AliceGame.JumpPadGrowing", nullptr, "FloatContactPad");
    auto* surface = f->make("Engine.Terrain", nullptr, "FloatContactTerrain");
    auto* state = static_cast<State*>(f->lk.find("AliceGame.AlicePlayerController.PlayerFloat", "State"));
    CHECK(pawn && controller && pad && surface && state);
    if (!pawn || !controller || !pad || !surface || !state) return;
    // Landed calls PlayConfigAnim even without a mesh. Install the same natives as scenario startup.
    register_anim_natives(*f->vm, world);
    register_audio_natives(*f->vm, world);
    register_ability_camera_natives(*f->vm);
    world.set_object(pawn, "Controller", controller);
    world.set_object(controller, "Pawn", pawn);
    world.set_object(controller, "MyAlicePawn", pawn);
    world.set_object(pawn, "JumpPad", pad);
    world.set_float(pawn, "FloatDownGravityZ", -375.f);
    world.set_float(pawn, "MaxFloatBoundSpeed", 500.f);
    world.set_float(pawn, "WalkableFloorZ", 0.7f);
    put<int32_t>(pawn, "Health", 100);
    put(pawn, "Mesh", static_cast<Object*>(nullptr));

    struct Contact : GeometryCollisionWorld {
        Object* surface = nullptr;
        Vec3 normal{};
        int sweeps = 0;
        bool sweep_cylinder(const Vec3& start, const Vec3& end, float, float, SweepHit* hit,
                            const Vec3*, const LineTraceQuery*) override {
            if (sweeps++ != 0) return false;
            hit->hit = true;
            hit->actor = surface;
            hit->normal = normal;
            hit->time = 0.5f;
            hit->location = {(start.x + end.x) / 2.f, (start.y + end.y) / 2.f, (start.z + end.z) / 2.f};
            hit->source = CollisionSource::Terrain;
            return true;
        }
    } contact;
    contact.surface = surface;
    contact.geometry.add_box({0, 0, 209.f}, {100, 100, 10.f}, surface);
    contact.geometry.finalize();
    const auto set_up = [&] {
        auto& frame = f->vm->state_of(controller);
        frame.state = state;
        frame.node = state;
        world.set_bool(pawn, "bInJumpPad", true);
        world.set_bool(pawn, "bFloatDown", true);
        world.set_byte(pawn, "Physics", PHYS_Float);
        world.set_vec(pawn, "Location", {0.f, 0.f, 300.f});
        world.set_vec(pawn, "Velocity", {100.f, 0.f, -200.f});
        world.set_vec(pawn, "Acceleration", {10.f, 0.f, 0.f});
        contact.sweeps = 0;
    };
    auto* previous = collision_world();
    const auto errors = world.event_errors();
    set_collision_world(&contact);
    contact.normal = {-0.9949874f, 0.f, 0.1f};
    set_up();
    tick_pawn(world, pawn, 0.02f);
    CHECK_EQ(contact.sweeps, 2);
    CHECK_EQ(pawn_movement_info(pawn).wall_hits, 1);
    CHECK_EQ(pawn_movement_info(pawn).landings, 0);
    CHECK(world.get_bool(pawn, "bInJumpPad"));
    CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Float);

    contact.normal = {-0.6f, 0.f, 0.8f};
    set_up();
    tick_pawn(world, pawn, 0.02f);
    CHECK_EQ(pawn_movement_info(pawn).landings, 1);
    CHECK(!world.get_bool(pawn, "bInJumpPad"));
    CHECK(!world.get_bool(pawn, "bFloatDown"));
    CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Walking);
    const auto* after = f->vm->current_state_frame(controller);
    if (!after || after->state != f->lk.find("AliceGame.AlicePlayerController.PlayerWalking", "State"))
        for (const auto& issue : world.event_errors())
            if (!errors.count(issue.first) || errors.at(issue.first) != issue.second)
                std::printf("    Float landing event: %s\n", issue.first.c_str());
    CHECK(after && after->state && after->state->name == names().make("PlayerWalking"));
    set_collision_world(previous);
    forget_pawn_movement(pawn);
}

TEST(w1_tv0043_active_double_jump_uses_cooked_ground_and_predictive_landing) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    register_ability_camera_natives(*f->vm);
    register_anim_natives(*f->vm, world);
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "LandingMovePawn");
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "LandingMoveController");
    auto* move = f->make("AliceGame.ASM_DoubleJump", pawn, "LandingMove");
    auto* cycle = f->make("AliceGame.AliceCycleFloatManager", controller, "LandingCycle");
    auto* floor = f->make("Engine.BlockingVolume", nullptr, "PredictiveFloor");
    auto* cylinder = f->make("Engine.CylinderComponent", pawn, "LandingMoveCylinder");
    CHECK(pawn && controller && move && cycle && floor && cylinder);
    if (!pawn || !controller || !move || !cycle || !floor || !cylinder) return;
    put(pawn, "Mesh", static_cast<Object*>(nullptr));
    put(pawn, "CollisionComponent", cylinder);
    put<int32_t>(pawn, "Health", 100);
    world.set_float(cylinder, "CollisionHeight", 79.f);
    world.set_object(pawn, "Controller", controller);
    world.set_object(controller, "Pawn", pawn);
    world.set_object(controller, "MyAlicePawn", pawn);
    world.set_object(controller, "CycleFloatManager", cycle);
    world.set_object(move, "PawnOwner", pawn);
    world.set_object(move, "PCOwner", controller);
    world.set_float(move, "PreLandTime", 0.1f);
    world.set_float(move, "GravityScale", 1.f);
    auto& moves = *reinterpret_cast<ScriptArray*>(pawn->props + prop(pawn, "SpecialMoves")->offset);
    if (moves.num < 5) array_resize(moves, 5, sizeof(Object*));
    auto** slots = static_cast<Object**>(moves.data);

    struct Probe : GeometryCollisionWorld {
        Object* floor = nullptr;
        float time = 0.4f, normal = 0.875f;
        int calls = 0;
        bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit,
                        const Object*, float, bool, SweepContact, const LineTraceQuery*) override {
            ++calls;
            CHECK_EQ(start.z, 100.f);
            CHECK_NEAR(end.y, 10.f, 1e-5f);
            CHECK_NEAR(end.z, 66.25f, 1e-5f);
            CHECK_EQ(extent.x + extent.y + extent.z, 0.f);
            hit->hit = true;
            hit->actor = floor;
            hit->time = time;
            hit->normal = {0, 0, normal};
            return true;
        }
    } probe;
    probe.floor = floor;
    auto* previous = collision_world();
    set_collision_world(&probe);
    auto* info = world.world_info();
    const float prior_gravity = world.get_float(info, "WorldGravityZ");
    world.set_float(info, "WorldGravityZ", -750.f);
    const auto run = [&](uint8_t physics, uint8_t status, bool has_move, bool lands, bool rays, float vz = -300.f) {
        probe.calls = 0;
        slots[4] = has_move ? move : nullptr;
        world.set_byte(pawn, "SpecialMove", 4);
        world.set_byte(pawn, "Physics", physics);
        world.set_byte(pawn, "CurrentJumpStatus", status);
        world.set_vec(pawn, "Location", {0, 0, 179});
        world.set_vec(pawn, "Velocity", {0, 100, vz});
        world.set_float(pawn, "JumpFallingTime", 0.048f);
        world.set_bool(cycle, "bDisableAfterLanded", false);
        tick_alice_special_move(world, pawn, 0.016f);
        CHECK_EQ(world.get_byte(pawn, "CurrentJumpStatus"), lands ? 4 : status);
        CHECK_EQ(world.get_bool(cycle, "bDisableAfterLanded"), lands);
        CHECK_EQ(world.get_byte(pawn, "SpecialMove"), 4);
        CHECK_EQ(world.get_byte(pawn, "Physics"), physics);
        CHECK_EQ(world.get_vec(pawn, "Location").z, 179.f);
        CHECK_EQ(probe.calls, rays ? 1 : 0);
        const bool falls = has_move && status == 3 && (physics == PHYS_Falling || physics == PHYS_Float);
        CHECK_NEAR(world.get_float(pawn, "JumpFallingTime"), falls ? 0.064f : 0.048f, 1e-5f);
        if (lands) {
            world.set_bool(cycle, "bDisableAfterLanded", false);
            tick_alice_special_move(world, pawn, 0.016f);
            CHECK(!world.get_bool(cycle, "bDisableAfterLanded"));
        }
    };
    for (const uint8_t mode : {PHYS_Walking, PHYS_Swimming, PHYS_Slide})
        run(mode, 3, true, true, false, 0.f);
    for (const uint8_t mode : {uint8_t{12}, uint8_t{18}})
        run(mode, 3, true, false, false);
    run(PHYS_Walking, 2, true, false, false);
    run(PHYS_Walking, 4, true, false, false);
    run(PHYS_Walking, 3, false, false, false);
    world.set_byte(floor, "CollisionType", 2);
    run(PHYS_Falling, 3, true, true, true);
    run(PHYS_Float, 3, true, true, true);
    run(PHYS_Falling, 3, true, false, false, 0.f);
    for (const float time : {0.f, 1.f}) {
        probe.time = time;
        run(PHYS_Falling, 3, true, false, true);
    }
    probe.time = 0.4f;
    probe.normal = 0.7f;
    run(PHYS_Falling, 3, true, false, true);
    probe.normal = 0.875f;
    world.set_byte(floor, "CollisionType", 1);
    run(PHYS_Falling, 3, true, false, true);

    run(PHYS_Walking, 3, true, true, false, 0.f);
    world.set_bool(controller, "bJumpFromJumpPad", true);
    CHECK(world.event_parms(move, "AnimCfg_AnimEndNotify", {}));
    CHECK_EQ(world.get_byte(pawn, "SpecialMove"), 0);
    CHECK_EQ(world.get_byte(pawn, "CurrentJumpStatus"), 0);
    CHECK(!world.get_bool(controller, "bJumpFromJumpPad"));
    world.set_float(info, "WorldGravityZ", prior_gravity);
    set_collision_world(previous);
}

TEST(w1_tv0043_npc_landed_calls_the_native_before_fallback_walking) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameKynapsePawn", nullptr, "NpcLandingPawn");
    auto* controller = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "NpcLandingController");
    auto* pad = f->make("AliceGame.JumpPadNPC", nullptr, "NpcLandingPad");
    auto* floor = f->make("Engine.BlockingVolume", nullptr, "NpcLandingFloor");
    CHECK(pawn && controller && pad && floor);
    if (!pawn || !controller || !pad || !floor) return;
    world.set_object(pawn, "Controller", controller);
    world.set_object(controller, "Pawn", pawn);
    world.set_bool(floor, "bCollideActors", true);
    put<int32_t>(pawn, "Health", 10);
    const auto* binding = f->vm->find_function(controller, names().make("NotifyNPCLandedFromFalling"));
    CHECK(binding);
    if (!binding) return;
    const auto original = f->vm->native_of(binding);
    CHECK(original);
    if (!original) return;

    static int calls = 0;
    calls = 0;
    CHECK(f->vm->register_native(binding->path(), [](Vm& vm, Frame& frame, Object* receiver, uint8_t*) {
        vm.finish(frame);
        auto* current = vm.world->get_object(receiver, "Pawn");
        CHECK_EQ(vm.world->get_byte(current, "Physics"), PHYS_Falling);
        CHECK(vm.world->get_vec(current, "Velocity").z < 0.f);
        ++calls;
    }));
    GeometryCollisionWorld collision;
    collision.geometry.add_box({0, 0, -10}, {100, 100, 10}, floor);
    collision.geometry.finalize();
    auto* previous = collision_world();
    set_collision_world(&collision);
    world.set_vec(pawn, "Location", {0.f, 0.f, 110.f});
    CHECK(place_pawn_on_floor(world, pawn));
    const auto center = world.get_vec(pawn, "Location");
    const auto land = [&](bool on_pad) {
        world.set_vec(pawn, "Location", center);
        world.set_vec(pawn, "Velocity", {0.f, 0.f, -300.f});
        world.set_byte(pawn, "Physics", PHYS_Falling);
        world.set_bool(pawn, "bInJumpPad", on_pad);
        world.set_object(pawn, "JumpPad", on_pad ? pad : nullptr);
        tick_pawn(world, pawn, 1.f / 30.f);
        CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Walking);
        CHECK(!world.get_bool(pawn, "bInJumpPad"));
        CHECK(!world.get_object(pawn, "JumpPad"));
    };
    land(false);
    CHECK_EQ(calls, 1);
    land(true);
    CHECK_EQ(calls, 1);
    CHECK(f->vm->register_native(binding->path(), original));
    world.set_byte(pawn, "Physics", PHYS_Falling);
    CHECK(call(world, controller, "NotifyNPCLandedFromFalling", {}));
    CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Falling);
    set_collision_world(previous);
    forget_pawn_movement(pawn);
}

TEST(w1_alc3_interp_actor_uses_the_live_door_pose_outside_its_cooked_bounds) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) return;
    constexpr char level[] = "Chapter1_W1_VoT_06_S";
    std::string error;
    auto package = Package::load_file(std::string(dir) + "/" + level + ".upk", &error);
    CHECK(package);
    if (!package) return;
    const auto* cooked = package.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(package)));
    if (!fixture.ok) return;
    auto* actor = fixture.lk.resolve(cooked, 96);
    auto* component = get<Object*>(actor, "CollisionComponent");
    CHECK(actor && component);
    if (!actor || !component) return;
    auto& world = *fixture.world;
    world.set_vec(actor, "Location", {10, 0, 500});
    world.set_rot(actor, "Rotation", {});
    world.set_vec(actor, "DrawScale3D", {1, 1, 1});
    world.set_float(actor, "DrawScale", 1.f);
    world.set_vec(component, "Scale3D", {1, 1, 1});
    world.set_bool(actor, "bCollideActors", true);
    world.set_bool(actor, "bBlockActors", true);
    world.set_bool(component, "CollideActors", true);
    world.set_bool(component, "BlockActors", true);
    world.set_bool(component, "BlockZeroExtent", true);
    world.set_bool(component, "BlockNonZeroExtent", true);

    CollisionGeometry closed;
    closed.add_triangle({10, 0, 500}, {110, 0, 500}, {10, 25, 500},
                        actor, component, CollisionSource::Convex);
    closed.finalize();
    alc3::Cook local;
    local.meshes.push_back({{{{0, 0, 0}, {100, 0, 0}, {0, 25, 0}}, CollisionSource::Convex}});
    local.placements.push_back({0, 1, 0, {1, 0, 0, 0, 1, 0, 0, 0, 1, 10, 0, 500}, {1, 1, 1}});
    const std::vector<uint8_t> key(32, 43);
    const std::vector<std::string> sources{level};
    char file[] = "/tmp/amr-door-collision-XXXXXX";
    const int fd = mkstemp(file);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    CollisionGeometry packed;
    const bool ready = closed.save_level_instanced(file, fixture.lk, key, sources, &error, &local) &&
                       packed.load_level_cooked(file, fixture.lk, key, sources, &error, 3);
    unlink(file);
    if (!ready) std::puts(error.c_str());
    CHECK(ready);
    if (!ready) return;
    const auto hit = [&](float x, float y) {
        return packed.line_trace({x, y, 600}, {x, y, 400});
    };
    CHECK(hit(20, 4).component == component);
    CHECK(!hit(995, 10).hit);
    world.set_vec(actor, "Location", {1000, 0, 500});
    world.set_rot(actor, "Rotation", {0, 16384, 0});
    CHECK(!hit(20, 4).hit);
    CHECK(hit(995, 10).component == component);
    CHECK(!hit(1010, 4).hit);
    CHECK(packed.point_check({995, 10, 500}, {1, 1, 1}));
    world.set_bool(actor, "bCollideActors", false);
    CHECK(!hit(995, 10).hit);
}

TEST(w1_tv0047_reticle_npc_socket_admission_and_order) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* npc = f->make("AliceGame.AliceGameBolterflyPawn", nullptr, "ReticleSocketFly");
    auto* nose = f->make("AliceGame.FlyNoseActor", nullptr, "ReticleSocketSnout");
    auto* lock = prop(npc, "LockOnInfo");
    auto* sockets = member(prop_struct_type(lock), "TargetSockets");
    CHECK(npc && nose && lock && sockets);
    if (!npc || !nose || !lock || !sockets) return;
    auto* inner = prop_inner(sockets);
    auto* type = prop_struct_type(inner);
    auto& items = *reinterpret_cast<ScriptArray*>(npc->props + lock->offset + sockets->offset);
    const int stride = prop_element_stride(inner);
    array_resize(items, 5, stride);
    const auto set = [&](int i, bool enabled, bool hidden, Vec3 point) {
        auto* row = static_cast<uint8_t*>(items.data) + stride*i;
        const auto* on = member(type, "bEnable");
        const auto* hide = member(type, "bHideUI");
        const auto* location = member(type, "CollisionLocation");
        bool_set(on, row+on->offset, enabled);
        bool_set(hide, row+hide->offset, hidden);
        std::memcpy(row+location->offset, &point, sizeof point);
    };
    set(0, true, false, {30, 4, 0});
    set(1, true, false, {-20, 2, 0});
    set(2, true, true, {30, 1, 0});
    set(3, false, false, {30, 1, 0});
    set(4, true, false, {70, -2, 0});
    Vec3 point{100, 0, 0};
    put_bool(npc, "bLineCheckPhysMatResult", false);
    CHECK(npc_reticle_socket_destination(w, npc, {}, {1, 0, 0}, &point));
    CHECK_EQ(point.x, -20.f);
    CHECK_EQ(point.y, 2.f);
    point = {100, 0, 0};
    put_bool(npc, "bLineCheckPhysMatResult", true);
    CHECK(!npc_reticle_socket_destination(w, npc, {}, {1, 0, 0}, &point));
    CHECK(!npc_reticle_socket_destination(w, nose, {}, {1, 0, 0}, &point));
    CHECK_EQ(point.x, 100.f);
}

TEST(w1_tv0047_shrink_ticks_use_default_cylinder_dimensions) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "ShrinkMoveAlice");
    auto* move = f->make("AliceGame.ASM_ToggleShrink", pawn, "ShrinkMove");
    auto* base = f->make("AliceGame.AlicePawn", nullptr, "ShrinkMoveDefaults");
    auto* live_cylinder = f->make("Engine.CylinderComponent", pawn, "ShrinkMoveCylinder");
    auto* base_cylinder = f->make("Engine.CylinderComponent", base, "ShrinkMoveBaseCylinder");
    CHECK(pawn && move && base && live_cylinder && base_cylinder);
    if (!pawn || !move || !base || !live_cylinder || !base_cylinder) return;
    pawn->archetype = base;
    put(pawn, "CollisionComponent", live_cylinder);
    put(base, "CollisionComponent", base_cylinder);
    CHECK_EQ(w.adopt_streamed_level(nullptr, {pawn}), 1u);
    for (auto* cyl : {live_cylinder, base_cylinder}) {
        w.set_float(cyl, "CollisionRadius", 34.f);
        w.set_float(cyl, "CollisionHeight", 79.f);
    }
    const auto* moves = prop(pawn, "SpecialMoves");
    auto& items = *reinterpret_cast<ScriptArray*>(pawn->props + moves->offset);
    array_resize(items, 53, sizeof(Object*));
    static_cast<Object**>(items.data)[52] = move;
    put<uint8_t>(pawn, "SpecialMove", 52);
    w.set_float(pawn, "DrawScale", 1.f);
    w.set_float(pawn, "ShrinkingCollisionScale", 0.5f);
    put(move, "PawnOwner", pawn);
    w.set_float(move, "ScaleSpeed", 2.5f);
    tick_alice_special_move(w, pawn, 0.1f);
    CHECK_EQ(w.get_float(pawn, "DrawScale"), 0.75f);
    CHECK_EQ(w.get_float(live_cylinder, "CollisionRadius"), 25.5f);
    CHECK_EQ(w.get_float(live_cylinder, "CollisionHeight"), 59.25f);
    tick_alice_special_move(w, pawn, 0.2f);
    CHECK_EQ(w.get_float(pawn, "DrawScale"), 0.5f);
    CHECK_EQ(w.get_float(live_cylinder, "CollisionRadius"), 17.f);
    CHECK_EQ(w.get_float(live_cylinder, "CollisionHeight"), 39.5f);
    CHECK_EQ(w.get_float(base_cylinder, "CollisionHeight"), 79.f);
}

TEST(w1_tv0047_dead_current_target_gets_cooked_lock_release_only_while_bound) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* controller = f->make("AliceGame.AlicePlayerController", nullptr, "UnlockController");
    auto* npc = f->make("AliceGame.AliceGameBolterflyPawn", nullptr, "UnlockDeadFly");
    auto* lock = f->make("AliceGame.TargetingMode_CombatLockon", controller, "UnlockMode");
    CHECK(controller && npc && lock);
    if (!controller || !npc || !lock) return;
    w.set_object(lock, "APC", controller);
    w.set_object(controller, "TargetingActor", npc);
    put<int32_t>(npc, "Health", 0);
    put_bool(npc, "bCanBeLockedOn", true);
    put_bool(npc, "bLockedOn", true);
    CHECK(w.event(lock, "PostLockOff"));
    CHECK(!w.get_bool(npc, "bLockedOn"));
    CHECK(w.get_bool(npc, "bCanBeLockedOn"));
    put_bool(npc, "bLockedOn", true);
    CHECK(w.event(controller, "ClearTargetInfo"));
    CHECK(w.get_object(controller, "TargetingActor") == nullptr);
    CHECK(w.event(lock, "PostLockOff"));
    CHECK(w.get_bool(npc, "bLockedOn"));
    // Cooked death bookkeeping is allowed to discard the target without
    // delivering an unlock. Conversely, the retain policy only sets a timer.
    auto* player = f->make("AliceGame.AlicePawn", nullptr, "UnlockPlayer");
    CHECK(player);
    if (!player) return;
    w.set_object(controller, "MyAlicePawn", player);
    const auto report_death = [&] {
        return w.event_parms(controller, "OnNPCDied", [&](Function* fn, uint8_t* parms) {
            for (const auto* p : fn->own_props) {
                if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object) {
                    std::memcpy(parms+p->offset, &npc, sizeof npc);
                    return;
                }
            }
        });
    };
    w.set_object(controller, "TargetingActor", npc);
    put_bool(player, "bEnableTargetOnDestroyedActor", false);
    CHECK(report_death());
    CHECK(w.get_object(controller, "TargetingActor") == nullptr);
    CHECK(w.get_bool(npc, "bLockedOn"));
    w.set_object(controller, "TargetingActor", npc);
    put_bool(player, "bEnableTargetOnDestroyedActor", true);
    CHECK(report_death());
    CHECK(w.get_object(controller, "TargetingActor") == npc);
    CHECK(w.get_bool(npc, "bLockedOn"));

}

TEST(w1_tv0047_cooked_keyhole_brush_blocks_only_overlapping_extents) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) return;
    constexpr char level[] = "Chapter1_W1_VoT_06";
    std::string error;
    auto package = Package::load_file(std::string(dir) + "/" + level + ".upk", &error);
    CHECK(package);
    if (!package) return;
    const auto* cooked = package.get();
    Fixture f;
    CHECK(f.load(std::move(package)));
    if (!f.ok) return;
    auto* brush = f.lk.resolve(cooked, 24);
    auto* component = f.lk.resolve(cooked, 51);
    CHECK(brush && component && get<Object*>(brush, "CollisionComponent") == component);
    if (!brush || !component) return;
    CollisionGeometry geometry;
    CHECK(geometry.build_level(f.lk, level, &error));
    const auto origin = f.world->get_vec(brush, "Location");
    const auto hit = [&](float x, Vec3 extent) {
        return geometry.line_trace({origin.x+x,origin.y-1130.f,origin.z+120.f},
                                   {origin.x+x,origin.y-1300.f,origin.z+120.f},
                                   extent, component);
    };
    CHECK(hit(-1120.f, {34, 34, 79}).component == component);
    CHECK(!hit(-1120.f, {17, 17, 39.5f}).hit);
    CHECK(!hit(-1120.f, {}).hit);
    CHECK(hit(-1080.f, {17, 17, 39.5f}).component == component);
}

TEST(w1_domino_interpolator_keeps_first_material_after_release) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) return;
    constexpr char level[] = "Chapter1_W1_VoT_02_S";
    std::string error;
    auto package = Package::load_file(std::string(dir) + "/" + level + ".upk", &error);
    CHECK(package);
    if (!package) return;
    auto* cooked = package.get();
    Fixture f;
    CHECK(f.load(std::move(package)));
    if (!f.ok) return;
    auto* domino = f.lk.resolve(cooked, 67);
    auto* component = get<Object*>(domino, "StaticMeshComponent");
    auto* mesh = get<Object*>(component, "StaticMesh");
    CHECK(domino && mesh);
    if (!domino || !mesh) return;
    CHECK(mesh->package == cooked);
    animtree_retain_level_assets(f.lk, {domino}, {level});
    const auto reads = io_counters().reads;
    auto* material = static_mesh_first_material(f.lk, mesh);
    CHECK(material);
    CHECK_EQ(io_counters().reads, reads);
    cooked->release_bytes();
    CHECK(static_mesh_first_material(f.lk, mesh) == material);
    CHECK_EQ(io_counters().reads, reads);
}

TEST(w1_streamed_fast_walk_keeps_the_shared_animation_tail) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    // VoT_04_S's placed AnimTree refers to this cooked clip by SequenceName.
    // At startup the shared package is resident, but the placed tree is not.
    auto* clip = f.lk.find("CH_Alice.AS_AliceL_Movement_MB.AnimSequence_3");
    CHECK(clip && clip->package);
    if (!clip || !clip->package) return;
    CHECK(get<Name>(clip, "SequenceName") == names().make("AliceL_Walk_Fast"));
    auto* package = clip->package;
    const auto index = clip->export_index;
    CHECK_EQ(package->retained_native_export_bytes(index), 0u);
    animtree_preload(f.lk, true);
    const auto retained = package->retained_native_export_bytes(index);
    CHECK(retained > 0);
    package->release_bytes();
    const auto reads = io_counters().reads;
    std::vector<uint8_t> bytes;
    std::string error;
    size_t omitted = 0;
    CHECK(package->read_native_export(index, bytes, &error, &omitted));
    CHECK_EQ(bytes.size(), retained);
    CHECK(omitted > 0);
    CHECK_EQ(io_counters().reads, reads);
}

TEST(w1_tv0049_force_reset_camera_dispatch_and_cooked_links) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) return;
    std::string error;
    auto level = Package::load_file(std::string(dir) + "/Chapter1_W1_Cin_Shrink.upk", &error);
    CHECK(level);
    if (!level) return;
    auto* package = level.get();
    Fixture f;
    CHECK(f.load(std::move(level)));
    if (!f.ok) return;
    auto* reset = f.lk.resolve(package, 251);
    auto* matinee = f.lk.resolve(package, 252);
    auto* data = f.lk.resolve(package, 42);
    auto* event_track = f.lk.resolve(package, 69);
    auto* touch = f.lk.resolve(package, 257);
    auto* cinematic = f.lk.resolve(package, 255);
    auto* broadcast = f.lk.resolve(package, 249);
    auto* player_var = f.lk.resolve(package, 275);
    CHECK(reset && matinee && data && event_track && touch && cinematic && broadcast && player_var);
    if (!(reset && matinee && data && event_track && touch && cinematic && broadcast && player_var)) return;
    CHECK(get_bool(reset, "bCallHandler"));
    CHECK(get_bool(player_var, "bAllPlayers"));
    CHECK(get_bool(cinematic, "bDisableInput"));
    CHECK(!get_bool(cinematic, "bHidePlayer"));
    CHECK_EQ(get<float>(data, "InterpLength"), 48.94499969482422f);
    CHECK(get_bool(event_track, "bFireEventsWhenJumpingForwards"));
    CHECK(get<Name>(broadcast, "EventName") == names().make("Cin_CatAliceShrink_Ended"));

    const auto output_connections = [](Object* op, int pin) {
        std::vector<std::pair<Object*, int>> result;
        Struct* outer = nullptr;
        auto* row = link(op, "OutputLinks", pin, &outer);
        auto* links_prop = member(outer, "Links");
        if (!row || !links_prop) return result;
        const auto& links = *reinterpret_cast<ScriptArray*>(row + links_prop->offset);
        auto* inner = prop_inner(links_prop);
        auto* layout = prop_struct_type(inner);
        for (int i = 0; i < links.num; ++i) {
            const auto* bytes = static_cast<const uint8_t*>(links.data) + i * prop_element_stride(inner);
            Object* target = nullptr;
            int input_index = -1;
            std::memcpy(&target, bytes + member(layout, "LinkedOp")->offset, sizeof target);
            std::memcpy(&input_index, bytes + member(layout, "InputLinkIdx")->offset, sizeof input_index);
            result.emplace_back(target, input_index);
        }
        return result;
    };
    const auto contains = [&](Object* op, int pin, Object* target, int index) {
        const auto rows = output_connections(op, pin);
        return std::find(rows.begin(), rows.end(), std::make_pair(target, index)) != rows.end();
    };
    CHECK(output_connections(reset, 0).empty());                         // G01
    {
        Struct* layout = nullptr;
        auto* row = link(reset, "OutputLinks", 0, &layout);
        auto* delay = member(layout, "ActivateDelay");
        auto* disabled = member(layout, "bDisabled");
        CHECK(row && delay && disabled);
        if (row && delay && disabled) {
            float value;
            std::memcpy(&value, row + delay->offset, sizeof value);
            CHECK_EQ(value, 0.f);
            CHECK(!bool_get(disabled, row + disabled->offset));
        }
    }
    CHECK(contains(matinee, 3, reset, 0));
    CHECK_EQ(output_connections(matinee, 3).size(), 1u);
    CHECK(contains(matinee, 0, broadcast, 0));                           // G02
    CHECK(contains(matinee, 0, cinematic, 1));
    CHECK(contains(touch, 0, matinee, 0));                              // G03
    CHECK(contains(touch, 0, cinematic, 0));
    auto* keys_prop = prop(event_track, "EventTrack");
    auto* keys_inner = keys_prop ? prop_inner(keys_prop) : nullptr;
    auto* key_type = keys_inner ? prop_struct_type(keys_inner) : nullptr;
    CHECK(key_type);
    if (!key_type) return;
    const auto keys = get<ScriptArray>(event_track, "EventTrack");
    bool reset_key = false;
    for (int i = 0; i < keys.num; ++i) {
        const auto* row = static_cast<const uint8_t*>(keys.data) + i * prop_element_stride(keys_inner);
        Name event;
        float time;
        std::memcpy(&event, row + member(key_type, "EventName")->offset, sizeof event);
        std::memcpy(&time, row + member(key_type, "Time")->offset, sizeof time);
        if (event == names().make("ResetCam")) reset_key |= time == 47.5f;
    }
    CHECK(reset_key);

    auto& w = *f.world;
    register_kismet_natives(*f.vm, w, false);
    auto& k = *w.kismet();
    CHECK(k.adopt_sequence(reset->outer, nullptr));
    k.set_trace(true);
    auto* pc = f.make("AliceGame.AlicePlayerController", nullptr, "ResetTestController");
    auto* pawn = f.make("AliceGame.AlicePawn", nullptr, "ResetTestPawn");
    auto* player_input = f.make("AliceGame.AlicePlayerInput", pc, "ResetTestInput");
    auto* object_var = f.make("Engine.SeqVar_Object", reset->outer, "ResetTarget");
    CHECK(pc && pawn && player_input && object_var);
    if (!(pc && pawn && player_input && object_var)) return;
    CHECK_EQ(w.adopt_streamed_level(nullptr, {pc, pawn}), 2u);
    put(pawn, "Controller", pc);
    struct Vector { const char* state; bool input, allow, own_pawn, pending, armed; int target; };
    constexpr Vector vectors[] = {
        {"PlayerWalking",   true, true, true, false, false, 0}, // A01
        {"PlayerWalking",  false, true, true, false, true,  0}, // A02
        {"FirstPersonView",false, true, true, true,  true,  0}, // A03
        {"PlayerFloat",    false, true, true, true,  false, 0}, // A04
        {"PlayerWalking",  false,false, true, false, false, 0}, // A05
        {"PlayerWalking",  false, true, true, false, false, 1}, // A06
        {"PlayerWalking",  false, true,false, false, false, 0}, // A07
        {"PlayerWalking",  false, true, true, false, true,  2}, // A08
    };
    for (const auto& v : vectors) {
        auto* state = f.lk.find(std::string("AliceGame.AlicePlayerController.") + v.state);
        CHECK(state && state->kind == ObjKind::State);
        if (!state || state->kind != ObjKind::State) return;
        f.vm->state_of(pc).state = static_cast<State*>(state);
        put(pc, "PlayerInput", v.target == 2 ? nullptr : player_input);
        put(pc, "MyAlicePawn", v.own_pawn ? pawn : nullptr);
        put(pc, "Pawn", v.own_pawn ? pawn : nullptr);
        put_bool(player_input, "bDisableInputInCinematic", v.input);
        put_bool(pc, "bAllowForceResetCamera", v.allow);
        // The generic flag is deliberately the opposite of the input flag.
        put_bool(pc, "bCinematicMode", !v.input);
        w.set_rot(pc, "Rotation", {121, 242, 363});
        put_bool(pawn, "bForceResetCamera", v.pending);
        put(pawn, "ForceResetCameraElapsedTime", 0.2f);
        put(pawn, "OldForceResetCameraElapsedTime", 0.19f);
        put<Object*>(object_var, "ObjValue", v.target == 2 ? pawn : nullptr);
        variable(reset, 0, "Target", v.target ? object_var : player_var, false, "Targets");
        const auto first = k.trace_lines().size();
        CHECK(k.activate_input(reset, 0));
        CHECK(!get_bool(reset, "bActive"));
        CHECK(output_impulse(reset, 0));
        int calls = 0;
        for (size_t i = first; i < k.trace_lines().size(); ++i)
            calls += k.trace_lines()[i].second.find("handler OnForceResetCamera ") != std::string::npos;
        CHECK_EQ(calls, v.target == 1 ? 0 : 1);
        CHECK_EQ(get_bool(pawn, "bForceResetCamera"), v.pending || v.armed);
        CHECK_EQ(get<float>(pawn, "ForceResetCameraElapsedTime"), v.armed ? 0.f : 0.2f);
        CHECK_EQ(get<float>(pawn, "OldForceResetCameraElapsedTime"), 0.19f);
        CHECK_EQ(w.get_rot(pc, "Rotation").yaw, 242);
    }

    // The inherited Target link enumerates all live player controllers.
    // This also distinguishes the native link from GetObjectValue(),
    // which only returns one pawn-facing object even for bAllPlayers.
    auto* second = f.make("AliceGame.AlicePlayerController", nullptr, "SecondResetController");
    auto* second_pawn = f.make("AliceGame.AlicePawn", nullptr, "SecondResetPawn");
    CHECK(second && second_pawn);
    if (!second || !second_pawn) return;
    CHECK_EQ(w.adopt_streamed_level(nullptr, {second, second_pawn}), 2u);
    f.vm->state_of(second).state = f.vm->state_of(pc).state;
    put(second, "MyAlicePawn", second_pawn);
    put(second, "Pawn", second_pawn);
    put_bool(second, "bAllowForceResetCamera", true);
    put(pc, "PlayerInput", player_input);
    variable(reset, 0, "Target", player_var, false, "Targets");
    put_bool(pawn, "bForceResetCamera", false);
    CHECK(k.activate_input(reset, 0));
    CHECK(get_bool(pawn, "bForceResetCamera"));
    CHECK(get_bool(second_pawn, "bForceResetCamera"));
    put_bool(pawn, "bForceResetCamera", false);
    put_bool(second_pawn, "bForceResetCamera", false);
    put_bool(reset, "bCallHandler", false);
    CHECK(k.activate_input(reset, 0));
    CHECK(!get_bool(pawn, "bForceResetCamera"));
    CHECK(!get_bool(second_pawn, "bForceResetCamera"));
    CHECK(w.event_errors().empty());
}

TEST(w1_tv0049_force_reset_camera_cooked_modifier) {
    if (skip_if_no_data()) return;
    Fixture fixture;
    CHECK(fixture.load());
    if (!fixture.ok) return;
    auto* f = &fixture;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "ResetModifierPawn");
    auto* pc = f->make("AliceGame.AlicePlayerController", nullptr, "ResetModifierController");
    auto* input = f->make("AliceGame.AlicePlayerInput", pc, "ResetModifierInput");
    auto* camera = f->make("AliceGame.AlicePlayerCamera", pc, "ResetModifierCamera");
    auto* modifier = f->make("AliceGame.AliceCamMod_BackOfPlayer", camera, "ResetModifier");
    auto* defaults = f->lk.find("CHAR_ArcheTypes.Archetype_AliceWonderland");
    CHECK(pawn && pc && input && camera && modifier && defaults);
    if (!(pawn && pc && input && camera && modifier && defaults)) return;
    pawn->archetype = defaults;
    CHECK_EQ(get<float>(defaults, "CamLocDelay"), 0.1f);
    CHECK_EQ(get<float>(defaults, "CamDistDelay"), 0.125f);
    put(modifier, "CameraOwner", camera);
    put(camera, "PCOwner", pc);
    auto* cc = prop(camera, "CameraCache");
    auto* pov = member(prop_struct_type(cc), "POV");
    auto* cache_rot = member(prop_struct_type(pov), "Rotation");
    CHECK(cc && pov && cache_rot);
    if (!(cc && pov && cache_rot)) return;
    const Rot3 cache{100, 200, 300};
    std::memcpy(camera->props + cc->offset + pov->offset + cache_rot->offset, &cache, sizeof cache);
    const Rot3 initial_pawn{30, 40, 50}, initial_view{0, 0, 50};
    w.set_rot(pawn, "Rotation", initial_pawn);
    const auto set = [](Function* fn, uint8_t* parms, const char* field, const auto& value) {
        auto* p = member(fn, field);
        CHECK(p);
        if (p) std::memcpy(parms + p->offset, &value, sizeof value);
    };
    const auto equal_rot = [](Rot3 got, Rot3 want) {
        CHECK_EQ(got.pitch, want.pitch);
        CHECK_EQ(got.yaw, want.yaw);
        CHECK_EQ(got.roll, want.roll);
    };
    enum Lane { Blend, CachedTerminal, DeadZone, Snap, StyleFour };
    struct Vector {
        int32_t style, yaw, pitch;
        float wait, elapsed, old, dt;
        float end_elapsed, end_old;
        Rot3 delta;
        Lane lane;
    };
    constexpr Vector vectors[] = {
        {0, 8000, -2730, 0.3f, 0.f,  -7.f, 0.15f, 0.15f, 0.f,  {-1365, 4000, 0}, Blend},
        {0, -950,   250, 0.3f, 0.25f,0.21f,0.1f,  0.35f, 0.25f,{250, -950, 0}, Blend},
        {0, -950,   250, 0.3f, 0.35f,0.25f,0.01f, 0.36f, 0.35f,{}, CachedTerminal},
        {0,  100,   250, 0.3f, 0.3f, 0.25f,0.f,   0.3f,  0.3f, {250, 100, 0}, Blend},
        {0,  100,   250, 0.3f, 0.3f, 0.25f,0.01f, 0.31f, 0.3f, {}, CachedTerminal},
        {0,  -10,  4500, 0.3f, 0.1f, 0.05f,0.04f, 0.1f,  0.05f,{}, DeadZone},
        {0,  -11,  4500, 0.f,  0.1f, 0.05f,0.04f, 0.1f,  0.05f,{}, Snap},
        {4, 8000,  4500, 0.3f, 0.1f, 0.05f,0.04f, 0.1f,  0.05f,{}, StyleFour},
        {0,  -11,    -1, 0.3f, 0.f,  7.f, 0.15f, 0.15f, 0.f,  {0, -5, 0}, Blend},
        {0,   10,  4500,-0.1f, 0.1f, 0.05f,0.04f, 0.1f,  0.05f,{}, DeadZone},
    };
    auto* yaw_fn = f->vm->find_function(modifier, names().make("GetAliceViewDeltaYaw"));
    CHECK(yaw_fn && yaw_fn->return_prop);
    if (!yaw_fn || !yaw_fn->return_prop) return;
    CHECK(yaw_fn->return_prop->pk == PropKind::Float || yaw_fn->return_prop->pk == PropKind::Int);
    for (const int yaw : {8192, -8192}) {
        w.set_rot(pawn, "AliceCameraOrientation", {900, yaw - initial_pawn.yaw, 100});
        float measured = 0.f;
        CHECK(w.event_parms(modifier, "GetAliceViewDeltaYaw", [&](Function* fn, uint8_t* parms) {
            set(fn, parms, "MyAlicePawn", pawn);
            set(fn, parms, "ViewRotation", initial_view);
        }, [&](Function* fn, const uint8_t* parms) {
            auto* p = fn->return_prop;
            if (p->pk == PropKind::Float) std::memcpy(&measured, parms + p->offset, sizeof measured);
            else {
                int32_t yaw_value = 0;
                std::memcpy(&yaw_value, parms + p->offset, sizeof yaw_value);
                measured = float(yaw_value);
            }
        }));
        CHECK_NEAR(measured, float(yaw), 2.f);
    }
    // TV-0049 supplies the *post-helper* yaw units, including the exact
    // dead zone edge. Feed that one value at the test boundary so these
    // cases do not depend on which raw rotations round to those units.
    static int32_t yaw_sample = 0;
    yaw_fn->func_flags |= FUNC_Native;
    yaw_fn->script.clear();
    CHECK(f->vm->register_native(yaw_fn->path(), [](Vm& vm, Frame& frame, Object*, uint8_t* out) {
        vm.get_object(frame);
        Rot3 view;
        vm.get_struct(frame, &view, sizeof view);
        vm.finish(frame);
        const auto* ret = vm.linker().find_function(
            vm.linker().find_class("AliceGame.AliceCamMod_BackOfPlayer"),
            names().make("GetAliceViewDeltaYaw"))->return_prop;
        if (ret->pk == PropKind::Float) {
            const float value = float(yaw_sample);
            std::memcpy(out, &value, sizeof value);
        } else std::memcpy(out, &yaw_sample, sizeof yaw_sample);
    }));
    for (const auto& v : vectors) {
        yaw_sample = v.yaw;
        w.set_rot(pawn, "AliceCameraOrientation", {v.pitch - initial_pawn.pitch, 0, 0});
        put_bool(pawn, "bForceResetCamera", true);
        put(pawn, "ForceResetCameraWaitTime", v.wait);
        put(pawn, "ForceResetCameraElapsedTime", v.elapsed);
        put(pawn, "OldForceResetCameraElapsedTime", v.old);
        put(pawn, "CamLocDelay", 0.2f);
        put(pawn, "CamDistDelay", 0.3f);
        put(pawn, "CamRevolutionDelay", 0.4f);
        Rot3 view{}, delta{};
        CHECK(w.event_parms(modifier, "ImplementAliceCamBehaviors", [&](Function* fn, uint8_t* parms) {
            set(fn, parms, "CurCamBehavior", v.style);
            set(fn, parms, "APC", pc);
            set(fn, parms, "MyAlicePawn", pawn);
            set(fn, parms, "PlayerInput", input);
            set(fn, parms, "DeltaTime", v.dt);
            set(fn, parms, "out_ViewRotation", initial_view);
            set(fn, parms, "out_DeltaRot", Rot3{9, 8, 7});
        }, [&](Function* fn, const uint8_t* parms) {
            std::memcpy(&view, parms + member(fn, "out_ViewRotation")->offset, sizeof view);
            std::memcpy(&delta, parms + member(fn, "out_DeltaRot")->offset, sizeof delta);
        }));
        CHECK_EQ(get_bool(pawn, "bForceResetCamera"), v.lane == Blend || v.lane == StyleFour);
        CHECK(std::fabs(get<float>(pawn, "ForceResetCameraElapsedTime") - v.end_elapsed) < 1e-6f);
        CHECK_EQ(get<float>(pawn, "OldForceResetCameraElapsedTime"), v.end_old);
        equal_rot(view, v.lane == StyleFour ? Rot3{} : v.lane == CachedTerminal ? cache :
                        v.lane == Snap ? initial_pawn : initial_view);
        equal_rot(delta, v.delta);
        CHECK_EQ(get<float>(pawn, "CamLocDelay"), v.lane == StyleFour ? 0.2f : v.lane == Blend ? 0.f : 0.1f);
        CHECK_EQ(get<float>(pawn, "CamDistDelay"), v.lane == StyleFour ? 0.3f : v.lane == Blend ? 0.f : 0.125f);
        CHECK_EQ(get<float>(pawn, "CamRevolutionDelay"), v.lane == StyleFour ? 0.4f : 0.f);
    }
    CHECK(w.event_errors().empty());
}

TEST(w1_tv0051_shrink_geometry_completion) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "ShrinkCompletionPawn");
    auto* move = f->make("AliceGame.ASM_ToggleShrink", pawn, "ShrinkCompletionMove");
    auto* cylinder = f->make("Engine.CylinderComponent", pawn, "ShrinkLiveCylinder");
    auto* defaults = f->lk.find("CHAR_ArcheTypes.Archetype_AliceWonderland");
    CHECK(pawn && move && cylinder && defaults);
    if (!(pawn && move && cylinder && defaults)) return;
    pawn->archetype = defaults;
    put(pawn, "CollisionComponent", cylinder);
    add_object(pawn, "SpecialMoves", static_cast<Object*>(nullptr));
    const auto* moves = prop(pawn, "SpecialMoves");
    auto& items = *reinterpret_cast<ScriptArray*>(pawn->props + moves->offset);
    array_resize(items, 53, sizeof(Object*));
    static_cast<Object**>(items.data)[52] = move;
    put<uint8_t>(pawn, "SpecialMove", 52);
    put(pawn, "ShrinkingCollisionScale", 0.5f);
    put(pawn, "UnShrinkSpeed", 0.2f);
    put(move, "UnShrinkUpSpeed", 190.f);
    put(move, "AnimLength", 0.2f);
    CHECK_EQ(w.adopt_streamed_level(nullptr, {pawn}), 1u);
    struct Vector { float scale, speed, dt, end; bool prior, owner, finish, write; };
    constexpr Vector vectors[] = {
        {1.f,     2.5f, 0.1f,  0.75f,   false, true,  false, true }, // T01
        {0.55f,   2.5f, 0.025f,0.5f,    false, true,  true,  true },
        {0.50005f,2.5f, 0.f,   0.5f,    false, true,  true,  true },
        {0.5002f, 2.5f, 0.f,   0.5002f, false, true,  false, true },
        {0.95f,  -2.5f, 0.025f,1.f,     false, true,  true,  true },
        {0.5f,    2.5f, 0.025f,0.5f,    true,  true,  true,  false},
        {0.5f,    0.f,  0.025f,0.5f,    false, true,  false, true },
        {0.75f,   2.5f, 0.1f,  0.75f,   false, false, false, false},
    };
    auto* previous = collision_world();
    set_collision_world(nullptr);
    for (const auto& v : vectors) {
        put<Object*>(move, "PawnOwner", v.owner ? pawn : nullptr);
        put_bool(move, "ShrinkFinished", v.prior);
        put(move, "ScaleSpeed", v.speed);
        put(pawn, "DrawScale", v.scale);
        put(cylinder, "CollisionRadius", 100.f);
        put(cylinder, "CollisionHeight", 100.f);
        w.set_vec(pawn, "Location", {0.f, 0.f, 500.f});
        w.set_byte(pawn, "Physics", PHYS_Walking);
        tick_alice_special_move(w, pawn, v.dt);
        CHECK_EQ(get<float>(pawn, "DrawScale"), v.end);
        CHECK_EQ(get_bool(move, "ShrinkFinished"), v.finish);
        CHECK_NEAR(get<float>(cylinder, "CollisionRadius"), v.write ? 34.f*v.end : 100.f, 1e-4);
        CHECK_NEAR(get<float>(cylinder, "CollisionHeight"), v.write ? 79.f*v.end : 100.f, 1e-4);
        CHECK_EQ(w.get_byte(pawn, "Physics"), v.write && v.speed > 0 ? PHYS_Falling : PHYS_Walking);
        const float dz = !v.write ? 0.f : v.speed > 0.f ? (v.end - v.scale)*79.f*v.end :
                         v.speed < 0.f ? 190.f*v.dt : 0.f;
        CHECK_NEAR(w.get_vec(pawn, "Location").z, 500.f + dz, 1e-4);
    }
    set_collision_world(previous);
    forget_pawn_movement(pawn);
}

TEST(w1_tv0051_oriental_rock_query_delivers_the_first_actor) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "RockQueryPawn");
    auto* pc = f->make("AliceGame.AlicePlayerController", nullptr, "RockQueryController");
    Object collection_storage;
    collection_storage.cls = f->lk.find_class("Engine.StaticMeshCollectionActor");
    collection_storage.name = names().make("RockCollection");
    auto* collection = collection_storage.cls ? &collection_storage : nullptr;
    auto* actor = f->make("Engine.StaticMeshActor", nullptr, "RockStatic");
    auto* interp = f->make("Engine.InterpActor", nullptr, "RockInterp");
    auto* owned = f->make("Engine.StaticMeshComponent", actor, "OwnedProbeMesh");
    auto* component = f->make("Engine.StaticMeshComponent", collection, "CollectionProbeMesh");
    auto* non_mesh = f->make("Engine.CylinderComponent", collection, "NotAMesh");
    CHECK(pawn && pc && collection && actor && interp && owned && component && non_mesh);
    if (!(pawn && pc && collection && actor && interp && owned && component && non_mesh)) return;
    put(pc, "MyAlicePawn", pawn);
    put(actor, "StaticMeshComponent", owned);
    for (auto* a : {actor, interp}) put_bool(a, "bCollideActors", true);
    for (auto* c : {owned, component, non_mesh}) put_bool(c, "CollideActors", true);
    w.set_vec(pawn, "Location", {12.f, 34.f, 567.f});
    const auto query = [&](Object* expect, bool rock) {
        Object* traced = pawn;
        bool result = false;
        CHECK(w.event_parms(pc, "IsWalkingOnOrientalRock", [&](Function* fn, uint8_t* parms) {
            std::memcpy(parms + member(fn, "TracedBaseActor")->offset, &traced, sizeof traced);
        }, [&](Function* fn, const uint8_t* parms) {
            std::memcpy(&traced, parms + member(fn, "TracedBaseActor")->offset, sizeof traced);
            result = bool_get(fn->return_prop, parms + fn->return_prop->offset);
        }, true));
        if (traced != expect || result != rock)
            std::printf("    rock query expected %s/%d, got %s/%d\n",
                        expect ? expect->path().c_str() : "None", int(rock),
                        traced ? traced->path().c_str() : "None", int(result));
        CHECK(traced == expect);
        CHECK_EQ(result, rock);
    };
    struct Vector { Object* actor; Object* component; const char* mesh; bool hit_uses_mesh, rock; };
    const Vector vectors[] = {
        {nullptr,    nullptr,   nullptr,                     false, false}, // R01
        {collection, component, "GiantOrientalRock_Wall",     true,  true },
        {collection, non_mesh,  "GiantOrientalRock_Wall",     true,  false},
        {actor,      non_mesh,  "alt_ORIENTALROCK_PLAT_B",    false, true },
        {actor,      owned,     "OrientalRock_Boulder",      false, false},
        {interp,     component, "GiantOrientalRock_Pillar",   true,  false},
        {collection, component, "earth_orientalRock_RockD_V01", true, true},
        {actor,      nullptr,   "giantorientalrock_pillar",   false, true },
        {actor,      component, "OrientalRock_Wall",          true,  false},
    };
    auto* previous = collision_world();
    auto* mesh_class = f->lk.find_class("Engine.StaticMesh");
    CHECK(mesh_class);
    if (!mesh_class) return;
    Object deeper;
    deeper.cls = mesh_class;
    deeper.name = names().make("OrientalRock_Plat_Deeper");
    for (const auto& v : vectors) {
        Object asset;
        asset.cls = mesh_class;
        if (v.mesh) asset.name = names().make(v.mesh);
        Object* mesh = v.mesh ? &asset : nullptr;
        put<Object*>(owned, "StaticMesh", v.hit_uses_mesh ? nullptr : mesh);
        put<Object*>(component, "StaticMesh", v.hit_uses_mesh ? mesh : &deeper);
        GeometryCollisionWorld collision;
        if (v.actor)
            collision.geometry.add_box({12.f,34.f,500.f}, {10.f,10.f,1.f}, v.actor, v.component);
        collision.geometry.add_box({12.f,34.f,365.f}, {10.f,10.f,1.f}, collection, component);
        collision.geometry.finalize();
        set_collision_world(&collision);
        query(v.actor, v.rock);
    }
    put<Object*>(owned, "StaticMesh", nullptr);
    put<Object*>(component, "StaticMesh", nullptr);
    set_collision_world(previous);
}

TEST(w1_tv0051_cooked_shrink_start_and_end_lanes) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    auto& w = *f.world;
    register_kismet_natives(*f.vm, w, false);
    register_audio_natives(*f.vm, w);
    register_anim_natives(*f.vm, w);
    register_ability_camera_natives(*f.vm);
    auto* pawn = f.make("AliceGame.AlicePawn", nullptr, "ShrinkTransitionPawn");
    auto* pc = f.make("AliceGame.AlicePlayerController", nullptr, "ShrinkTransitionController");
    auto* player_input = f.make("AliceGame.AlicePlayerInput", pc, "ShrinkTransitionInput");
    auto* move = f.make("AliceGame.ASM_ToggleShrink", pawn, "ShrinkTransitionMove");
    auto* cylinder = f.make("Engine.CylinderComponent", pawn, "ShrinkTransitionCylinder");
    auto* archetype = f.lk.find("CHAR_ArcheTypes.Archetype_AliceWonderland");
    CHECK(pawn && pc && player_input && move && cylinder && archetype);
    if (!(pawn && pc && player_input && move && cylinder && archetype)) return;
    pawn->archetype = archetype;
    put(pawn, "CollisionComponent", cylinder);
    put(pawn, "CylinderComponent", cylinder);
    put(pawn, "Controller", pc);
    put(pc, "Pawn", pawn);
    put(pc, "MyAlicePawn", pawn);
    put(pc, "PlayerInput", player_input);
    put(move, "PCOwner", pc);
    put(move, "PawnOwner", pawn);
    put(pawn, "ShrinkingCollisionScale", 0.5f);
    put(pawn, "ShrinkSpeed", 0.2f);
    put(pawn, "UnShrinkSpeed", 0.2f);
    put(pawn, "ShrinkJumpZ", 96.f);
    CHECK_EQ(w.adopt_streamed_level(nullptr, {pc, pawn}), 2u);
    auto* cfg = prop(move, "AnimCfg_ToggleShrink");
    auto* fmt = prop_struct_type(cfg);
    auto* rate = member(fmt, "PlayRate");
    auto* clips = member(fmt, "AnimationNames");
    CHECK(cfg && rate && clips);
    if (!(cfg && rate && clips)) return;
    uint8_t shadow = 0xff;
    for (uint8_t type = 0; type < 16 && shadow == 0xff; ++type) {
        put(pawn, "ArcheTypeID", type);
        CHECK(w.event_parms(pawn, "IsInShadowMode", {}, [&](Function* fn, const uint8_t* parms) {
            if (bool_get(fn->return_prop, parms + fn->return_prop->offset)) shadow = type;
        }));
    }
    CHECK(shadow != 0xff);
    for (const auto& v : std::array<std::array<float, 3>, 4>{{
            {1.f, 2.5f, 1.f}, {0.5f, -2.5f, 1.5f}, {1.f, 2.5f, 2.f}, {0.75f, 1.25f, 1.f}}}) {
        put<uint8_t>(pawn, "ArcheTypeID", v[2] == 2.f ? shadow : get<uint8_t>(archetype, "ArcheTypeID"));
        put(pawn, "DrawScale", v[0]);
        put_bool(move, "ShrinkFinished", true);
        CHECK(w.event(move, "SpecialMoveStarted"));
        CHECK_NEAR(get<float>(move, "ScaleSpeed"), v[1], 1e-5);
        CHECK(!get_bool(move, "ShrinkFinished"));
        float authored_rate = 0.f;
        std::memcpy(&authored_rate, move->props + cfg->offset + rate->offset, sizeof authored_rate);
        CHECK_EQ(authored_rate, v[2]);
        const auto& names_array = *reinterpret_cast<const ScriptArray*>(
            move->props + cfg->offset + clips->offset);
        CHECK(names_array.num > 0);
        if (names_array.num > 0)
            CHECK(*static_cast<const Name*>(names_array.data) == names().make("AliceW_Shrink"));
    }

    // The animation boundary evaluates both operands, never key state.
    auto* previous = collision_world();
    auto* floor = f.make("Engine.StaticMeshActor", nullptr, "ShrinkRockFloor");
    auto* floor_component = f.make("Engine.StaticMeshComponent", floor, "ShrinkRockFloorComponent");
    Object floor_asset;
    floor_asset.cls = f.lk.find_class("Engine.StaticMesh");
    floor_asset.name = names().make("GiantOrientalRock_Wall");
    CHECK(floor && floor_component && floor_asset.cls);
    if (!(floor && floor_component && floor_asset.cls)) return;
    put_bool(floor, "bCollideActors", true);
    put_bool(floor_component, "CollideActors", true);
    put(floor_component, "StaticMesh", &floor_asset);
    put(floor, "StaticMeshComponent", floor_component);
    GeometryCollisionWorld rock_floor;
    rock_floor.geometry.add_box({0,0,350}, {100,100,10}, floor, floor_component);
    rock_floor.geometry.finalize();
    struct End { float scale, speed; bool finished, stable, held, rock; };
    for (const auto& end : std::array<End, 5>{{
            {0.5f, 0.f, true, true, true, false}, {0.5f, 0.f, false, false, true, false},
            {0.5001f, 100.f, true, false, true, true}, {1.f, 0.f, true, false, false, true},
            {0.5f, 30.f, true, true, false, true}}}) {
        set_collision_world(end.rock ? &rock_floor : nullptr);
        update_input_key_level(player_input, names().make("XboxTypeS_LeftShoulder"),
                               end.held ? InputKeyEvent::Pressed : InputKeyEvent::Released);
        w.set_vec(pawn, "Location", {0.f, 0.f, 500.f});
        w.set_vec(pawn, "Velocity", {end.speed, 0.f, 0.f});
        put(pawn, "DrawScale", end.scale);
        put(cylinder, "CollisionHeight", 79.f*end.scale);
        put(cylinder, "CollisionRadius", 34.f*end.scale);
        put_bool(pawn, "bShrinkingModeActive", true);
        put_bool(pc, "bShrinkingModeActive", true);
        put_bool(pc, "IsShrinking", true);
        put_bool(move, "ShrinkFinished", end.finished);
        CHECK(w.event(move, "SpecialMoveEnded"));
        CHECK_EQ(get<float>(pawn, "DrawScale"), end.stable ? 0.5f : 1.f);
        CHECK_EQ(get_bool(pc, "bShrinkingModeActive"), end.stable);
        CHECK_EQ(get_bool(pawn, "bShrinkingModeActive"), end.stable);
        CHECK(!get_bool(pc, "IsShrinking"));
        CHECK(get_bool(move, "ShrinkFinished"));
        CHECK_EQ(w.get_vec(pawn, "Location").z, !end.stable && end.rock && end.speed > 0 ? 520.f : 500.f);
    }
    set_collision_world(nullptr);
    // Verify cooked return-to-size admission independently of the animation
    // end. The vectors supply the clearance result and inspect the submitted
    // move requests. The live replay separately runs the real grow transition.
    auto* clearance = f.vm->find_function(pawn, names().make("CanUnShrinking"));
    auto* submit = f.vm->find_function(pawn, names().make("DoSpecialMove"));
    CHECK(clearance && submit);
    if (!(clearance && submit)) { set_collision_world(previous); return; }
    static bool can_grow;
    static std::vector<uint8_t> requests;
    CHECK(f.vm->register_native(clearance->path(), [](Vm& vm, Frame& frame, Object*, uint8_t* result) {
        vm.finish(frame);
        if (result) put_bool(result, can_grow);
    }));
    submit->func_flags |= FUNC_Native;
    submit->script.clear();
    CHECK(f.vm->register_native(submit->path(), [](Vm& vm, Frame& frame, Object*, uint8_t* result) {
        requests.push_back(vm.get_byte(frame));
        vm.get_bool(frame);
        vm.get_object(frame);
        vm.get_int(frame);
        vm.finish(frame);
        if (result) put_bool(result, true);
    }));
    struct Request { bool call, held, entering, blocked, forbid, cooldown, falling, retry, admitted; };
    constexpr Request requests_to_test[] = {
        {false,true, false,false,false,false,false,false,false},
        {true, false,true, false,false,false,true, true, false},
        {true, false,false,true, false,false,false,true, false},
        {true, false,false,false,true, false,false,false,false},
        {true, false,false,false,false,true, false,false,false},
        {true, false,false,false,false,false,false,false,true },
        {true, true, false,false,false,false,true, false,true },
    };
    for (auto v : requests_to_test) {
        requests.clear();
        can_grow = !v.blocked;
        update_input_key_level(player_input, names().make("XboxTypeS_LeftShoulder"),
                               v.held ? InputKeyEvent::Pressed : InputKeyEvent::Released);
        w.set_byte(pawn, "Physics", v.falling ? PHYS_Falling : PHYS_Walking);
        put_bool(pawn, "bCanShrink", true);
        put_bool(pc, "bPendingShrinkRequest", false);
        put_bool(pc, "bShrinkingModeActive", true);
        put_bool(pawn, "bShrinkingModeActive", true);
        put_bool(pc, "IsShrinking", v.entering);
        put_bool(pc, "IsUnShrinking", false);
        put_bool(pc, "bTryUnShrinkNow", false);
        put_bool(pc, "bCanNotGrowBig", v.forbid);
        put_bool(pc, "ShrinkingCoolDown", v.cooldown);
        if (v.call) CHECK(w.event(pc, "UnShrinking"));
        CHECK_EQ(get_bool(pc, "bTryUnShrinkNow"), v.retry);
        CHECK_EQ(get_bool(pc, "bShrinkingModeActive"), !v.admitted);
        CHECK_EQ(get_bool(pawn, "bShrinkingModeActive"), !v.admitted);
        CHECK_EQ(get_bool(pc, "IsUnShrinking"), v.admitted);
        const auto expected = !v.admitted ? std::vector<uint8_t>{} :
                              v.falling ? std::vector<uint8_t>{52, 3} : std::vector<uint8_t>{52};
        CHECK(requests == expected);
    }
    set_collision_world(previous);
    put<Object*>(floor_component, "StaticMesh", nullptr);
    if (!w.event_errors().empty())
        for (const auto& row : w.event_errors()) std::printf("    shrink fixture %s\n", row.first.c_str());
    CHECK(w.event_errors().empty());
}

// Verify the placed TV-0052 Kismet graph and field vectors against the cook,
// independently of which route segments the host can currently walk.
TEST(w1_tv0052_cooked_super_pad_graph) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir || !*dir) {
        amrtest::skip("AMR_W1_FIGHT_PACKAGES is not set");
        return;
    }
    Fixture f;
    std::string err;
    for (const char* short_name : {"P", "VoT_03_S", "VoT_04_AL_S", "VoT_04_S"}) {
        const auto path = std::string(dir) + "/Chapter1_W1_" + short_name + ".upk";
        auto package = Package::load_file(path, Package::Mode::kStream, &err);
        CHECK(package);
        if (!package) return;
        f.lk.add_package(std::move(package));
    }
    CHECK(f.load());
    if (!f.ok) return;
    const auto resolve = [&](const char* suffix, int index) -> Object* {
        for (const auto& pkg : f.lk.packages())
            if (pkg->name() == std::string("Chapter1_W1_") + suffix)
                return f.lk.resolve(pkg.get(), index);
        return nullptr;
    };
    const auto elements = [](Property* p, uint8_t* owner) {
        std::vector<uint8_t*> result;
        if (!p || p->pk != PropKind::Array || !owner) return result;
        const auto& array = *reinterpret_cast<const ScriptArray*>(owner + p->offset);
        const int stride = prop_element_stride(prop_inner(p));
        for (int i = 0; i < array.num; ++i)
            result.push_back(static_cast<uint8_t*>(array.data) + size_t(i) * stride);
        return result;
    };
    const auto ref = [](Property* p, const uint8_t* entry) {
        Object* value = nullptr;
        if (p) std::memcpy(&value, entry + p->offset, sizeof value);
        return value;
    };
    const auto description = [](Struct* type, uint8_t* entry) {
        auto* p = member(type, "LinkDesc");
        return p ? str_get(*reinterpret_cast<ScriptArray*>(entry + p->offset)) : std::string();
    };

    using Edge = std::pair<int, int>;
    struct Links {
        const char* package;
        int index;
        std::map<std::string, std::vector<Edge>> expected;
    };
    const Links links[] = {
        {"VoT_03_S", 1218, {{"Touched", {{1185, 0}}}}},
        {"VoT_03_S", 1185, {{"Out", {{1205, 1}}}}},
        {"P", 598, {{"Touched", {{483, 0}}}}},
        {"P", 483, {}},
        {"VoT_04_AL_S", 256, {{"Touched", {{250, 0}}}}},
        {"VoT_04_AL_S", 250, {{"Out", {{253, 1}}}}},
        {"VoT_04_AL_S", 253, {}},
        {"VoT_04_AL_S", 255, {{"Touched", {{252, 0}}}, {"UnTouched", {{252, 1}}}}},
        {"VoT_04_AL_S", 254, {{"Touched", {{251, 0}}}}},
        {"VoT_04_S", 1544, {{"Touched", {{1528, 0}}}, {"UnTouched", {{1528, 1}}}}},
        {"VoT_04_S", 1543, {{"Touched", {{1507, 0}}}}},
        {"VoT_04_S", 1507, {{"Out", {{1531, 1}}}}},
        {"VoT_04_S", 1541, {{"Touched", {{1514, 0}}}}},
        {"VoT_04_S", 1537, {{"Touched", {{1506, 0}}}}},
        {"VoT_04_S", 1506, {{"Finished", {{1526, 0}, {1530, 0}}}}},
        {"VoT_04_S", 1526, {{"Out", {{1505, 0}}}}},
        {"VoT_04_S", 1505, {{"Out", {{1530, 1}}}}},
        {"VoT_04_S", 1546, {{"Touched", {{1513, 0}, {1529, 0}, {1519, 0}}}}},
        {"VoT_04_S", 1513, {{"Completed", {{1529, 1}, {1527, 0}}}}},
    };
    for (const auto& c : links) {
        auto* op = resolve(c.package, c.index);
        CHECK(op && op->props);
        if (!op || !op->props) continue;
        auto* outputs = prop(op, "OutputLinks");
        auto* out_type = prop_struct_type(prop_inner(outputs));
        auto* connections = member(out_type, "Links");
        auto* connection_type = prop_struct_type(prop_inner(connections));
        std::map<std::string, std::vector<Edge>> actual;
        for (auto* entry : elements(outputs, op->props)) {
            for (auto* edge : elements(connections, entry)) {
                auto* to = ref(member(connection_type, "LinkedOp"), edge);
                int32_t index = 0;
                if (auto* field = member(connection_type, "InputLinkIdx"))
                    std::memcpy(&index, edge + field->offset, sizeof index);
                CHECK(to && to->package == op->package);
                if (to) actual[description(out_type, entry)].emplace_back(to->export_index + 1, index);
            }
        }
        CHECK(actual == c.expected);
    }

    struct Target { const char* package; int index; const char* pin; int destination; };
    const Target targets[] = {
        {"P", 483, "Teleport Target", 371},
        {"VoT_04_AL_S", 250, "Target", 14},
        {"VoT_04_S", 1507, "Target", 266},
        {"VoT_04_S", 1526, "Destination", 1394},
        {"VoT_04_S", 1527, "Destination", 1396},
        {"VoT_04_AL_S", 251, "Path Node", 236},
    };
    for (const auto& c : targets) {
        auto* op = resolve(c.package, c.index);
        CHECK(op && op->props);
        if (!op || !op->props) continue;
        auto* variables = prop(op, "VariableLinks");
        auto* type = prop_struct_type(prop_inner(variables));
        std::vector<int> actual;
        for (auto* entry : elements(variables, op->props)) {
            if (description(type, entry) != c.pin) continue;
            auto* objects = member(type, "LinkedVariables");
            for (auto* var : elements(objects, entry)) {
                auto* object = get<Object*>(ref(prop_inner(objects), var), "ObjValue");
                CHECK(object && object->package == op->package);
                if (object) actual.push_back(object->export_index + 1);
            }
        }
        CHECK(actual == std::vector<int>{c.destination});
    }

    CHECK_EQ(int(get<uint8_t>(resolve("VoT_03_S", 1185), "CollisionType")), 2);
    CHECK_EQ(int(get<uint8_t>(resolve("VoT_04_AL_S", 250), "CollisionType")), 2);
    CHECK_EQ(int(get<uint8_t>(resolve("VoT_04_S", 1507), "CollisionType")), 2);

    auto& w = *f.world;
    const auto check_vector = [](Vec3 actual, Vec3 expected) {
        CHECK_EQ(actual.x, expected.x);
        CHECK_EQ(actual.y, expected.y);
        CHECK_EQ(actual.z, expected.z);
    };
    const auto check_rotation = [](Rot3 actual, Rot3 expected) {
        CHECK_EQ(actual.pitch, expected.pitch);
        CHECK_EQ(actual.yaw, expected.yaw);
        CHECK_EQ(actual.roll, expected.roll);
    };
    auto* f01 = resolve("VoT_04_S", 302);
    CHECK(f01 && f01->props);
    check_vector(w.get_vec(f01, "Location"), {-148127.234375f, -83043.5859375f, -132338.0f});
    check_vector(w.get_vec(f01, "ZoneVelocity"), {0.0f, 0.0f, 4500.0f});
    CHECK(get<Object*>(f01, "CylinderComponent") == resolve("VoT_04_S", 183));
    auto* f02 = resolve("VoT_04_S", 1832);
    CHECK(f02 && f02->props);
    check_vector(w.get_vec(f02, "Location"), {-148285.078125f, -83315.8984375f, -128962.203125f});
    CHECK(get<Object*>(f02, "CylinderComponent") == resolve("VoT_04_S", 196));
    auto* f03 = resolve("VoT_04_S", 196);
    CHECK(f03 && f03->props);
    CHECK_EQ(w.get_float(f03, "CollisionRadius"), 1715.0f);
    auto* f04 = resolve("VoT_04_S", 1394);
    CHECK(f04 && f04->props);
    check_vector(w.get_vec(f04, "Location"), {-165404.0625f, -77081.8671875f, -121375.2109375f});
    check_rotation(w.get_rot(f04, "Rotation"), {0, -7628, 0});
    auto* f05 = resolve("VoT_04_S", 1396);
    CHECK(f05 && f05->props);
    check_vector(w.get_vec(f05, "Location"), {-165411.90625f, -77087.5546875f, -121193.2109375f});
    check_rotation(w.get_rot(f05, "Rotation"), {0, -7968, 0});
    auto* f06 = resolve("VoT_04_S", 269);
    CHECK(f06 && f06->props);
    CHECK_EQ(w.get_float(f06, "InterpLength"), 3.5f);
    auto* f07 = resolve("VoT_04_AL_S", 14);
    CHECK(f07 && f07->props);
    CHECK(w.get_bool(f07, "bHidden"));
    CHECK(get<Object*>(f07, "CollisionComponent") == resolve("VoT_04_AL_S", 309));
    auto* f08 = resolve("VoT_04_S", 266);
    CHECK(f08 && f08->props);
    CHECK(w.get_bool(f08, "bHidden"));
    CHECK(get<Object*>(f08, "CollisionComponent") == resolve("VoT_04_S", 1728));
    auto* f09 = resolve("VoT_04_S", 1505);
    CHECK(f09 && f09->props);
    CHECK_EQ(w.get_float(f09, "FadeOpacity"), 0.0f);

    // F01/F02 inherit effective cylinder fields. P03–P06 are overlap
    // queries against the authored high trigger, not launch predictions.
    const auto trigger = actor_shape(w, f02);
    CHECK(trigger.kind == ActorShape::Kind::Cylinder);
    check_vector(trigger.half_extent, {1715.f, 1715.f, 40.f});
    const auto pad = actor_shape(w, f01);
    CHECK(pad.kind == ActorShape::Kind::Cylinder);
    check_vector(pad.half_extent, {80.f, 80.f, 30.f});
    for (auto [height, expected] : {std::pair{-132275.625f, false}, {-129090.f, false},
                                   {-129041.f, true}, {-128962.203125f, true}}) {
        ActorShape alice;
        alice.kind = ActorShape::Kind::Cylinder;
        alice.location = {pad.location.x, pad.location.y, height};
        alice.half_extent = {17.f, 17.f, 39.5f};
        CHECK_EQ(shapes_overlap(trigger, alice), expected);
    }
}

TEST(w1_tv0053_collection_transform_and_collision) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir || !*dir) {
        amrtest::skip("AMR_W1_FIGHT_PACKAGES is not set");
        return;
    }
    const auto load = [&](const char* suffix) {
        return Package::load_file(std::string(dir) + "/Chapter1_W1_" + suffix + ".upk", nullptr);
    };
    auto al = load("VoT_04_AL"), main = load("VoT_04");
    CHECK(al && main);
    if (!al || !main) return;
    const auto* al_package = al.get();
    const auto* main_package = main.get();
    Fixture f;
    CHECK(f.load(std::move(al), std::move(main)));
    if (!f.ok) return;
    auto& w = *f.world;
    const auto al_export = [&](int id) { return f.lk.resolve(al_package, id); };
    auto* collection = al_export(908);
    CHECK(collection);
    if (!collection) return;
    std::vector<float> parents;
    CHECK_EQ(collision_collection_matrices(al_export(907), nullptr), 100u);
    CHECK_EQ(collision_collection_matrices(collection, &parents), 63u);
    if (parents.size() != 63 * 16) return;
    const auto components = get<ScriptArray>(collection, "StaticMeshComponents");
    CHECK_EQ(components.num, 63);
    if (!components.data || components.num != 63) return;
    struct Placement {
        int component, slot, mesh;
        Vec3 scale;
        float parent[16], world[16];
    };
    constexpr Placement placed[] = {
        {1014, 48, 904, {1.5f,1.5f,1.0f},
         {0.887588500977f,-0.460512161255f,-0.010737660341f,0.0f,0.460628598928f,0.887187123299f,0.0268398933113f,0.0f,-0.00283378362656f,-0.0287688523531f,0.999582052231f,0.0f,-149808.34375f,-80536.046875f,-132980.859375f,1.0f},
         {1.33138275146f,-0.690768241882f,-0.0161064905114f,0.0f,0.690942898393f,1.33078068495f,0.0402598399669f,0.0f,-0.00283378362656f,-0.0287688523531f,0.999582052231f,0.0f,-149808.34375f,-80536.046875f,-132980.859375f,1.0f} },
        {1017, 51, 904, {1.0f,1.0f,0.5f},
         {0.633162021637f,-0.773927986622f,-0.0118880709633f,0.0f,0.773900747299f,0.632721543312f,0.0272228699178f,0.0f,-0.0135467033833f,-0.0264366753399f,0.999558627605f,0.0f,-149103.28125f,-80398.3828125f,-132647.34375f,1.0f},
         {0.633162021637f,-0.773927986622f,-0.0118880709633f,0.0f,0.773900747299f,0.632721543312f,0.0272228699178f,0.0f,-0.00677335169166f,-0.01321833767f,0.499779313803f,0.0f,-149103.28125f,-80398.3828125f,-132647.34375f,1.0f} },
        {1026, 57, 903, {1.0f,1.0f,1.0f},
         {-0.713469088078f,0.670981407166f,-0.201855897903f,0.0f,-0.654666960239f,-0.741030693054f,-0.149280682206f,0.0f,-0.249745994806f,0.0256412252784f,0.967971861362f,0.0f,-149555.15625f,-81139.3671875f,-132487.59375f,1.0f},
         {-0.713469088078f,0.670981407166f,-0.201855897903f,0.0f,-0.654666960239f,-0.741030693054f,-0.149280682206f,0.0f,-0.249745994806f,0.0256412252784f,0.967971861362f,0.0f,-149555.15625f,-81139.3671875f,-132487.59375f,1.0f} },
        {1027, 44, 903, {1.0f,1.0f,1.0f},
         {-0.8608507514f,0.508820533752f,-0.0061358846724f,0.0f,-0.508839309216f,-0.860859394073f,0.001917438698f,0.0f,-0.00430650170892f,0.00477280793712f,0.999979317188f,0.0f,-149123.84375f,-80944.578125f,-132516.609375f,1.0f},
         {-0.8608507514f,0.508820533752f,-0.0061358846724f,0.0f,-0.508839309216f,-0.860859394073f,0.001917438698f,0.0f,-0.00430650170892f,0.00477280793712f,0.999979317188f,0.0f,-149123.84375f,-80944.578125f,-132516.609375f,1.0f} },
    };
    for (const auto& expected : placed) {
        auto* component = al_export(expected.component);
        CHECK(component && component == static_cast<Object**>(components.data)[expected.slot]);
        CHECK(get<Object*>(component, "StaticMesh") == al_export(expected.mesh));
        float matrix[16];
        std::copy_n(parents.data() + expected.slot * 16, 16, matrix);
        for (int i = 0; i < 16; ++i) CHECK_EQ(matrix[i], expected.parent[i]);
        Vec3 scale;
        collision_compose_collection_transform(component, matrix, &scale);
        CHECK_NEAR(scale.x, expected.scale.x, 1e-6f);
        CHECK_NEAR(scale.y, expected.scale.y, 1e-6f);
        CHECK_NEAR(scale.z, expected.scale.z, 1e-6f);
        const float row_scale[4] = {scale.x, scale.y, scale.z, 1.f};
        for (int i = 0; i < 16; ++i)
            CHECK_NEAR(matrix[i] * row_scale[i / 4], expected.world[i], 2e-6f);
    }

    for (int id : {974, 1014, 1017, 1026, 1027}) {
        auto* component = al_export(id);
        CHECK(w.get_bool(component, "CollideActors"));
        CHECK(w.get_bool(component, "BlockActors"));
        CHECK(w.get_bool(component, "BlockZeroExtent"));
        CHECK_EQ(w.get_bool(component, "BlockNonZeroExtent"), id != 974);
        CHECK(!w.get_bool(component, "BlockRigidBody"));
    }

    // A scalar, a local rotation and a local translation cannot be
    // emulated by separately scaling the parent's basis rows.
    auto* local = f.make("Engine.StaticMeshComponent", nullptr, "CollectionRelativeFixture");
    CHECK(local);
    if (!local) return;
    put(local, "Scale", 2.f);
    put(local, "Scale3D", Vec3{1.f, -0.5f, 3.f});
    put(local, "Rotation", Rot3{0, 16384, 0});
    put(local, "Translation", Vec3{1.f, 2.f, 3.f});
    float matrix[16] = {2,0,0,0, 0,3,0,0, 0,0,4,0, 10,20,30,1};
    Vec3 scale;
    collision_compose_collection_transform(local, matrix, &scale);
    CHECK_NEAR(matrix[1] * scale.x, 6.f, 1e-5f);
    CHECK_NEAR(matrix[4] * scale.y, 2.f, 1e-5f);
    CHECK_NEAR(matrix[10] * scale.z, 24.f, 1e-5f);
    CHECK_EQ(matrix[12], 12.f);
    CHECK_EQ(matrix[13], 26.f);
    CHECK_EQ(matrix[14], 42.f);

    // Check the independently modelled ray and floor contacts in the
    // actual ALC3 cook. AMR reports swept triangle/box centers rather
    // than retail SAT times, so allow a small tolerance for extent hits.
    struct RestoreMode { bool previous; ~RestoreMode() { set_cooked_collision_flags(previous); } };
    RestoreMode restore{cooked_collision_flags()};
    set_cooked_collision_flags(true);
    CollisionGeometry al_geometry, main_geometry;
    const auto bake = [&](const Package* package, CollisionGeometry& geometry) {
        char path[] = "/tmp/amr-tv0053-XXXXXX";
        const int fd = mkstemp(path);
        if (fd < 0) return false;
        close(fd);
        const std::string level = package->name();
        const std::vector<uint8_t> key(32, 53);
        const std::vector<std::string> sources{al_package->name(), main_package->name()};
        std::string error;
        CollisionGeometry packer;
        const bool ok = packer.cook_level_instanced(path, f.lk, level, key, sources, &error) &&
                        geometry.load_level_cooked(path, f.lk, key, sources, &error, 3);
        unlink(path);
        if (!ok) std::puts(error.c_str());
        return ok;
    };
    const bool ready = bake(al_package, al_geometry) && bake(main_package, main_geometry);
    CHECK(ready);
    if (!ready) return;
    struct Probe {
        int component;
        float x, y, top, bottom, expected;
        bool extent, use_union = false;
    };
    constexpr Probe probes[] = {
        {1026, -149400.0f, -81180.0f, -131700.0f, -132440.0f, -131780.271f, false},
        {1027, -149400.0f, -81180.0f, -131700.0f, -132440.0f, -131871.784f, false},
        {974, -149400.0f, -81180.0f, -131700.0f, -132440.0f, -132201.971f, false},
        {1026, -149400.0f, -81180.0f, -131700.0f, -132315.125f, -131735.934f, true},
        {1027, -149400.0f, -81180.0f, -131700.0f, -132315.125f, -131832.13f, true},
        {1026, -149405.0625f, -81182.3828125f, -131700.0f, -132315.125f, -131737.177f, true},
        {1027, -149405.0625f, -81182.3828125f, -131700.0f, -132315.125f, -131832.14f, true},
        {1014, -149580.0f, -80620.0f, -131796.0f, -132310.0f, -132297.444f, true},
        {1014, -149580.0f, -80620.0f, -131796.0f, -132310.0f, -132297.329f, true, true},
        {1026, -149405.0625f, -81182.3828125f, -131700.0f, -132315.125f, -131737.058f, true, true},
        {1027, -149405.0625f, -81182.3828125f, -131700.0f, -132315.125f, -131832.026f, true, true},
        {1014, -149590.0f, -80620.0f, -131796.0f, -132310.0f, -132297.472f, true},
        {1026, -149580.0f, -80640.0f, -131793.0f, -132310.0f, -131796.68f, true},
        {1014, -149580.0f, -80640.0f, -131793.0f, -132310.0f, -132298.019f, true},
        {1014, -149570.0f, -80615.0f, -131796.0f, -132310.0f, -132297.272f, true},
        {0, -149400.0f, -81180.0f, -131700.0f, -132440.0f, -132354.625f, false},
        {0, -149405.0625f, -81182.3828125f, -131700.0f, -132440.0f, -132354.625f, false},
        {1014, -149580.0f, -80620.0f, -132272.444f, -132322.444f, -132297.444f, true},
        {1017, -149500.0f, -80620.0f, -132270.821f, -132320.821f, -132295.821f, true},
        {1049, -149100.0f, -80440.0f, -132248.413f, -132298.413f, -132273.413f, true},
    };
    for (const auto& p : probes) {
        auto* component = p.component ? al_export(p.component) : nullptr;
        const auto extent = p.extent ? Vec3{17,17,39.5f} : Vec3{};
        const Vec3 from{p.x,p.y,p.top}, to{p.x,p.y,p.bottom};
        auto hit = p.component ? al_geometry.line_trace(from, to, extent, component)
                                     : main_geometry.line_trace(from, to, extent, f.lk.resolve(main_package, 1870));
        if (p.use_union) {
            LineTraceQuery query;
            query.complex = true;
            const auto kdop = al_geometry.line_trace(from, to, extent, component, -2.f,
                                                     false, SweepContact::Any, nullptr, &query);
            if (kdop.hit && (!hit.hit || kdop.time < hit.time)) hit = kdop;
        }
        CHECK(hit.hit);
        if (hit.hit) CHECK_NEAR(hit.location.z, p.expected, p.extent ? 2.5f : 0.05f);
    }
    // The placed component is the cook's instance input, not a mutation of
    // the shared rock. Keep the legacy cache namespace untouched.
    auto* scaled_rock = al_export(1017);
    const auto old_translation = get<Vec3>(scaled_rock, "Translation");
    const auto cache_key = [&] {
        std::vector<uint8_t> key;
        collision_cache_inputs(f.lk, {al_package->name()}, &key, true);
        return key;
    };
    const auto cooked_before = cache_key();
    set_cooked_collision_flags(false);
    const auto legacy_before = cache_key();
    const Vec3 local_shift{0, 0, 12};
    put(scaled_rock, "Translation", local_shift);
    CHECK(legacy_before == cache_key());
    set_cooked_collision_flags(true);
    CHECK(cooked_before != cache_key());

    const Vec3 top{-149500.f,-80620.f,-132230.f}, bottom{top.x,top.y,-132350.f};
    constexpr Vec3 extent{17,17,39.5f};
    const auto original = al_geometry.line_trace(top, bottom, extent, scaled_rock);
    CollisionGeometry shifted;
    const bool rebaked = bake(al_package, shifted);
    put(scaled_rock, "Translation", old_translation);
    CHECK(rebaked);
    if (!rebaked) return;
    const auto moved = shifted.line_trace(top, bottom, extent, scaled_rock);
    CHECK(original.hit && moved.hit);
    if (original.hit && moved.hit)
        CHECK_NEAR(moved.location.z - original.location.z, 12.f, .08f);

}

TEST(w1_tv0054_component_960_step_sequence) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir || !*dir) {
        amrtest::skip("AMR_W1_FIGHT_PACKAGES is not set");
        return;
    }
    const auto file = std::string(dir) + "/Chapter1_W1_VoT_04_AL.upk";
    auto level = Package::load_file(file, nullptr);
    CHECK(level);
    if (!level) return;
    const auto* package = level.get();
    Fixture f;
    CHECK(f.load(std::move(level)));
    if (!f.ok) return;
    auto* tunnel = f.lk.resolve(package, 960);
    CHECK(tunnel);
    if (!tunnel) return;
    struct RestoreMode { bool old; ~RestoreMode() { set_cooked_collision_flags(old); } };
    RestoreMode restore{cooked_collision_flags()};
    set_cooked_collision_flags(true);

    char path[] = "/tmp/amr-tv0054-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    const std::string name = package->name();
    const std::vector<std::string> sources{name};
    const std::vector<uint8_t> key(32, 54);
    std::string error;
    CollisionGeometry packer, geometry;
    const bool ready = packer.cook_level_instanced(path, f.lk, name, key, sources, &error) &&
                       geometry.load_level_cooked(path, f.lk, key, sources, &error, 3);
    unlink(path);
    if (!ready) std::puts(error.c_str());
    CHECK(ready);
    if (!ready) return;

    constexpr float old_width = 17.f * .70710678f;
    const Vec3 old_extent{old_width,old_width,39.5f};
    const Vec3 wide = retail_movement_extent(17.f,39.5f);
    struct Sequence {
        Vec3 start, horizontal;
        float rise;
        bool retail, adjusted;
        Vec3 expected[3];
        bool hits[3];
    };
    constexpr Sequence sequences[] = {
        {{-148953.140625f, -80383.546875f, -132282.359375f}, {16.0f, 0.0f, 0.0f}, 37.0f, false, true,
         {{-148953.141f, -80383.547f, -132245.359f}, {-148953.141f, -80383.547f, -132245.359f}, {-148953.141f, -80383.547f, -132282.359f}}, {false, true, false}},
        {{-148953.140625f, -80383.546875f, -132282.359375f}, {16.0f, 0.0f, 0.0f}, 16.0f, false, true,
         {{-148953.141f, -80383.547f, -132266.359f}, {-148937.141f, -80383.547f, -132266.359f}, {-148937.141f, -80383.547f, -132272.856f}}, {false, false, true}},
        {{-148953.140625f, -80383.546875f, -132282.359375f}, {16.0f, 0.0f, 0.0f}, 37.0f, true, false,
         {{-148953.141f, -80383.547f, -132255.984f}, {-148937.141f, -80383.547f, -132255.984f}, {-148937.141f, -80383.547f, -132273.856f}}, {true, false, true}},
        {{-148953.140625f, -80383.546875f, -132282.359375f}, {16.0f, 0.0f, 0.0f}, 37.0f, true, true,
         {{-148953.141f, -80383.547f, -132256.984f}, {-148937.141f, -80383.547f, -132256.984f}, {-148937.141f, -80383.547f, -132272.856f}}, {true, false, true}},
        {{-148953.140625f, -80383.546875f, -132282.359375f}, {10.0f, 4.0f, 0.0f}, 37.0f, true, true,
         {{-148953.141f, -80383.547f, -132256.984f}, {-148943.141f, -80379.547f, -132256.984f}, {-148943.141f, -80379.547f, -132272.856f}}, {true, false, true}},
        {{-148961.140625f, -80383.546875f, -132282.359375f}, {16.0f, 0.0f, 0.0f}, 37.0f, true, true,
         {{-148961.141f, -80383.547f, -132245.359f}, {-148961.141f, -80383.547f, -132245.359f}, {-148961.141f, -80383.547f, -132282.359f}}, {false, true, false}},
        {{-148953.140625f, -80383.546875f, -132282.359375f}, {20.0f, -8.0f, 0.0f}, 37.0f, true, true,
         {{-148953.141f, -80383.547f, -132256.984f}, {-148933.141f, -80391.547f, -132256.984f}, {-148933.141f, -80391.547f, -132272.856f}}, {true, false, true}},
    };
    for (const auto& test : sequences) {
        Vec3 position = test.start;
        const Vec3 extent = test.retail ? wide : old_extent;
        const Vec3 moves[] = {{0,0,test.rise}, test.horizontal, {0,0,-test.rise}};
        for (int i = 0; i != 3; ++i) {
            const Vec3 d = moves[i];
            const Vec3 end{position.x+d.x, position.y+d.y, position.z+d.z};
            const auto hit = geometry.line_trace(position, end, extent, tunnel, -2.f,
                                                 true, SweepContact::Blocking, &d);
            CHECK_EQ(hit.hit, test.hits[i]);
            const float length = std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);
            const float t = hit.hit ? std::max(0.f, hit.time -
                retail_step_pullback(length, !test.adjusted) / length) : 1.f;
            position = {position.x+d.x*t, position.y+d.y*t, position.z+d.z*t};
            // AMR sweeps triangle surfaces, the lab models convex SAT.
            CHECK_NEAR(position.x, test.expected[i].x, .1f);
            CHECK_NEAR(position.y, test.expected[i].y, .1f);
            CHECK_NEAR(position.z, test.expected[i].z, .1f);
        }
    }
    constexpr Vec3 upper{-148953.140625f,-80383.546875f,-132245.359375f};
    const auto lip = geometry.line_trace(upper, {upper.x+16,upper.y,upper.z}, old_extent,
                                         tunnel, -2.f, true, SweepContact::Blocking);
    CHECK(lip.hit);
    CHECK_NEAR(lip.normal.x, -.904826f, .001f);
    CHECK_NEAR(lip.normal.y, -.425782f, .001f);
    CHECK_NEAR(lip.normal.z, 0.f, .001f);
}

// TV-0056 fixed-box geometry cases. Test the production triangle sweeps at
// representable float32 starts, not retail's hull-level start-overlap policy
// or the wider approach lattice (R04-R06, H01-H02, S04 and W05).
TEST(w1_tv0056_tunnel_and_keyhole_bevel) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir || !*dir) {
        amrtest::skip("AMR_W1_FIGHT_PACKAGES is not set");
        return;
    }
    const auto file = std::string(dir) + "/Chapter1_W1_VoT_04_AL.upk";
    auto level = Package::load_file(file, nullptr);
    CHECK(level);
    if (!level) return;
    const auto* package = level.get();
    Fixture f;
    CHECK(f.load(std::move(level)));
    if (!f.ok) return;
    struct RestoreMode { bool old; ~RestoreMode() { set_cooked_collision_flags(old); } };
    RestoreMode restore{cooked_collision_flags()};
    set_cooked_collision_flags(true);

    char path[] = "/tmp/amr-tv0056-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    const std::string name = package->name();
    const std::vector<std::string> sources{name};
    const std::vector<uint8_t> key(32, 56);
    std::string error;
    CollisionGeometry packer, geometry;
    const bool ready = packer.cook_level_instanced(path, f.lk, name, key, sources, &error) &&
                       geometry.load_level_cooked(path, f.lk, key, sources, &error, 3);
    unlink(path);
    if (!ready) std::puts(error.c_str());
    CHECK(ready);
    if (!ready) return;

    struct Placement {
        int component, collection, row, mesh;
        float expected[16];
    };
    constexpr Placement placed[] = {
        {960, 907, 33, 895,
         {-.425820917f,.904807448f,0,0,-.904807448f,-.425820917f,0,0,0,0,1,0,
          -148600.96875f,-80353.828125f,-132313.140625f,1}},
        {1017, 908, 51, 904,
         {.633162022f,-.773927987f,-.011888071f,0,.773900747f,.632721543f,.02722287f,0,
          -.006773352f,-.013218338f,.499779314f,0,-149103.28125f,-80398.3828125f,-132647.34375f,1}},
        {1049, 908, 38, 894,
         {-.122030057f,.992526412f,0,0,-.992526412f,-.122030057f,0,0,0,0,1,0,
          -149093.3125f,-80436.578125f,-132327.203125f,1}},
    };
    for (const auto& entry : placed) {
        auto* component = f.lk.resolve(package, entry.component);
        auto* collection = f.lk.resolve(package, entry.collection);
        const auto components = get<ScriptArray>(collection, "StaticMeshComponents");
        std::vector<float> parents;
        collision_collection_matrices(collection, &parents);
        CHECK(component && components.data && components.num > entry.row);
        CHECK(parents.size() >= size_t(entry.row + 1) * 16);
        if (!component || !components.data || components.num <= entry.row ||
            parents.size() < size_t(entry.row + 1) * 16) return;
        CHECK(component == static_cast<Object**>(components.data)[entry.row]);
        CHECK(get<Object*>(component, "StaticMesh") == f.lk.resolve(package, entry.mesh));
        float matrix[16];
        std::copy_n(parents.data() + entry.row * 16, 16, matrix);
        Vec3 scale;
        collision_compose_collection_transform(component, matrix, &scale);
        const float row_scale[] = {scale.x, scale.y, scale.z, 1.f};
        for (int i = 0; i < 16; ++i)
            CHECK_NEAR(matrix[i] * row_scale[i / 4], entry.expected[i], 2e-6f);
    }

    const Vec3 extent = retail_movement_extent(17.f, 39.5f);
    const auto plus = [](Vec3 a, Vec3 b) {
        return Vec3{a.x+b.x, a.y+b.y, a.z+b.z};
    };
    const auto trace = [&](Vec3 start, Vec3 delta, std::initializer_list<int> ids,
                           float min_z = -2.f) {
        CollisionHit best;
        for (const int id : ids) {
            auto* component = f.lk.resolve(package, id);
            CHECK(component);
            if (!component) continue;
            const auto candidate = geometry.line_trace(start, plus(start, delta), extent,
                component, min_z, true, SweepContact::Blocking, &delta);
            if (candidate.hit && (!best.hit || candidate.time < best.time)) best = candidate;
        }
        return best;
    };
    const auto check = [&](const char* id, Vec3 start, Vec3 delta,
                           std::initializer_list<int> ids, int component,
                           float raw_time, float used_time, Vec3 normal, bool accurate) {
        const auto hit = trace(start, delta, ids);
        const int actual = hit.component ? hit.component->export_index + 1 : 0;
        const float length = std::sqrt(delta.x*delta.x + delta.y*delta.y + delta.z*delta.z);
        const float used = hit.hit ? std::max(0.f, hit.time -
            retail_step_pullback(length, accurate) / length) : 1.f;
        if (actual != component || (component && std::fabs(hit.time - raw_time) > .005f))
            std::printf("    %s: component %d (expected %d), raw %.6f (expected %.6f), depth %.6f\n",
                        id, actual, component, hit.time, raw_time, hit.depth);
        CHECK_EQ(actual, component);
        if (!component || actual != component) return;
        CHECK_NEAR(hit.time, raw_time, .005f);
        CHECK_NEAR(used, used_time, .005f);
        CHECK_NEAR(hit.normal.x, normal.x, .002f);
        CHECK_NEAR(hit.normal.y, normal.y, .002f);
        CHECK_NEAR(hit.normal.z, normal.z, .002f);
    };
    // R01 and R02 round to the same host start. R02 carries the endpoint-
    // quantized reference and R03 covers the accurate/no-pullback variant.
    check("R02", {-148961.74759507f, -80383.762830873f, -132282.3020021f}, {9.5069700697007f, 3.0873308733087f, 0.21012710127101f}, {960},
          960, 0.12501072f, 0.02501072f, {-0.904825774f, -0.425782009f, 0.0f}, false);
    check("R03", {-148961.74759507f, -80383.762830873f, -132282.3020021f}, {9.5069700697007f, 3.0873308733087f, 0.21012710127101f}, {960},
          960, 0.124584337f, 0.124584337f, {-0.904825774f, -0.425782009f, 0.0f}, true);
    check("S01 up", {-148961.515625f, -80383.6875f, -132282.296875f}, {0.0f, 0.0f, 37.0f}, {960, 1017},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S01 forward", {-148961.515625f, -80383.6875f, -132245.296875f}, {9.275f, 3.012f, 0.205f}, {960, 1017},
          960, 0.102689972f, 0.002689972f, {-0.904825774f, -0.425782009f, 0.0f}, false);
    check("S01 wall_projection", {-148961.49067551f, -80383.679397804f, -132245.29632356f}, {0.519667341f, -1.104340704f, 0.204448556f}, {960, 1017},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S01 down", {-148960.97100817f, -80384.783738508f, -132245.091875f}, {0.0f, 0.0f, -37.0f}, {960, 1017},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S02", {-148961.515625f, -80383.6875f, -132245.296875f}, {9.275f, 3.012f, 0.205f}, {960, 1017},
          960, 0.102613621f, 0.002613621f, {-0.904825774f, -0.425782009f, 0.0f}, false);
    check("S03", {-148961.515625f, -80383.6875f, -132245.296875f}, {9.275f, 3.012f, 0.205f}, {960, 1017},
          960, 0.102689972f, 0.102689972f, {-0.904825774f, -0.425782009f, 0.0f}, true);
    check("S05 up", {-148961.515625f, -80383.6875f, -132282.296875f}, {0.0f, 0.0f, 16.0f}, {960},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S05 forward", {-148961.515625f, -80383.6875f, -132266.296875f}, {9.275f, 3.012f, 0.205f}, {960},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S05 down", {-148952.240625f, -80380.6755f, -132266.091875f}, {0.0f, 0.0f, -37.0f}, {960},
          960, 0.209840873f, 0.182813846f, {-8.64e-07f, 0.0f, 1.0f}, false);
    check("S06 up", {-148945.765625f, -80414.90625f, -132282.890625f}, {0.0f, 0.0f, 37.0f}, {960, 1017},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S06 forward", {-148945.765625f, -80414.90625f, -132245.890625f}, {9.275f, 3.012f, 0.205f}, {960, 1017},
          960, 0.003604481f, 0.0f, {-0.904825774f, -0.425782009f, 0.0f}, false);
    check("S06 wall_projection", {-148945.765625f, -80414.90625f, -132245.890625f}, {0.521069002f, -1.107319362f, 0.205f}, {960, 1017},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S06 down", {-148945.244556f, -80416.013569362f, -132245.685625f}, {0.0f, 0.0f, -37.0f}, {960, 1017},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S07 up", {-148945.765625f, -80414.90625f, -132282.890625f}, {0.0f, 0.0f, 37.0f}, {960, 1017, 1049},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S07 forward", {-148945.765625f, -80414.90625f, -132245.890625f}, {9.275f, 3.012f, 0.205f}, {960, 1017, 1049},
          960, 0.003604481f, 0.0f, {-0.904825774f, -0.425782009f, 0.0f}, false);
    check("S07 wall_projection", {-148945.765625f, -80414.90625f, -132245.890625f}, {0.521069002f, -1.107319362f, 0.205f}, {960, 1017, 1049},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("S07 down", {-148945.244556f, -80416.013569362f, -132245.685625f}, {0.0f, 0.0f, -37.0f}, {960, 1017, 1049},
          1049, 0.749378387f, 0.72235136f, {0.0f, 0.0f, 1.0f}, false);
    check("W01", {-149170.0f, -80465.0f, -132285.74816f}, {9.0f, 0.0f, 0.122f}, {960, 1017, 1049},
          1049, 0.706083981f, 0.606083981f, {-0.349544435f, -0.042976113f, 0.93593362f}, false);
    check("W02 up", {-149164.54524417f, -80465.0f, -132285.67421775f}, {0.0f, 0.0f, 37.0f}, {960, 1017, 1049},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("W02 forward", {-149164.54524417f, -80465.0f, -132248.67421775f}, {3.54524417f, 0.0f, 0.048057754f}, {960, 1017, 1049},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("W02 down", {-149161.0f, -80465.0f, -132248.62616f}, {0.0f, 0.0f, -37.0f}, {960, 1017, 1049},
          1049, 0.974268506f, 0.947241479f, {-0.349544435f, -0.042976113f, 0.93593362f}, false);
    check("W03", {-148960.0f, -80420.0f, -132271.912625f}, {80.0f, 0.0f, 0.0f}, {960, 1017, 1049},
          0, 0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, false);
    check("W04", {-148880.0f, -80420.0f, -132271.912625f}, {0.0f, 0.0f, -12.0f}, {960, 1017, 1049},
          960, 0.161944186f, 0.078610853f, {-1.57e-07f, 3.54e-07f, 1.0f}, false);
    const auto support = [&](const char* id, float x, float y, int component, float z) {
        const auto hit = trace({x,y,-132250.f}, {0,0,-80.f}, {component}, .7f);
        if (!hit.hit || std::fabs(hit.location.z-z) > .1f)
            std::printf("    %s: component %d, hit %d, floor %.6f (expected %.6f)\n",
                        id, component, hit.hit, hit.location.z, z);
        CHECK(hit.hit);
        if (hit.hit) CHECK_NEAR(hit.location.z, z, .1f);
    };
    support("P01", -148961.515625f, -80383.6875f, 1049, -132273.41262531f);
    support("P01", -148961.515625f, -80383.6875f, 1017, -132282.27205749f);
    support("P02", -148945.765625f, -80414.90625f, 1049, -132273.41262531f);
    support("P02", -148945.765625f, -80414.90625f, 1017, -132282.88428703f);
    support("P03", -149180.0f, -80480.0f, 1017, -132287.78041331f);
    support("P04", -149160.0f, -80460.0f, 1049, -132284.07103379f);
    support("P04", -149160.0f, -80460.0f, 1017, -132286.98039273f);
    // P05's bevel intersects another walkable triangle at this XY. Lock the
    // observed host surface separately from the lab's hull-2 Z (-132276.602).
    support("P05 triangle surface", -149140.f, -80460.f, 1049, -132274.1875f);
    support("P05", -149140.0f, -80460.0f, 1017, -132286.70933907f);
    support("P06", -149120.0f, -80440.0f, 1049, -132273.41262531f);
    support("P06", -149120.0f, -80440.0f, 1017, -132285.90931849f);
    support("P07", -148960.0f, -80420.0f, 1049, -132273.41262531f);
    support("P07", -148960.0f, -80420.0f, 1017, -132283.21192227f);
    support("P08", -148880.0f, -80420.0f, 960, -132273.85595523f);
    support("P08", -148880.0f, -80420.0f, 1017, -132282.12770762f);
}

TEST(w1_streamed_keyhole_bevel_keeps_cooked_mesh) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir || !*dir) {
        amrtest::skip("AMR_W1_FIGHT_PACKAGES is not set");
        return;
    }
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    const std::string name = "Chapter1_W1_VoT_04_AL";
    Streaming stream(f.lk, *f.vm, *f.world);
    stream.set_loader([&](const std::string& pkg, std::string* error) {
        return Package::load_file(std::string(dir) + "/" + pkg + ".upk", error);
    });
    CHECK(stream.load_asset_package(name));
    auto* comp = f.lk.find(name +
        ".TheWorld.PersistentLevel.StaticMeshCollectionActor_93.StaticMeshActor_41_SMC");
    CHECK(comp && comp->package && comp->export_index == 1048);
    if (!comp || !comp->package) return;
    auto* mesh = f.lk.resolve(comp->package, 894);
    CHECK(mesh);
    CHECK(get<Object*>(comp, "StaticMesh") == mesh);
}

TEST(w1_super_pad_teleport_dispatches_singular_target_to_cooked_handler) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir || !*dir) {
        amrtest::skip("AMR_W1_FIGHT_PACKAGES is not set");
        return;
    }
    auto level = Package::load_file(std::string(dir) + "/Chapter1_W1_VoT_04_S.upk", nullptr);
    CHECK(level);
    if (!level) return;
    const auto* package = level.get();
    Fixture f;
    CHECK(f.load(std::move(level)));
    if (!f.ok) return;
    auto* teleport = f.lk.resolve(package, 1526);
    auto* destination = f.lk.resolve(package, 1394);
    CHECK(teleport && destination);
    if (!teleport || !destination) return;
    CHECK(names().str(destination->name) == "PathNode_0");
    CHECK(get_bool(teleport, "bCallHandler"));
    CHECK(get_bool(teleport, "bUpdateRotation"));

    auto& w = *f.world;
    register_kismet_natives(*f.vm, w, false);
    auto& k = *w.kismet();
    CHECK(k.adopt_sequence(teleport->outer, nullptr));
    k.set_trace(true);
    auto* pawn = f.make("AliceGame.AlicePawn", nullptr, "TeleportTestPawn");
    auto* object_var = f.make("Engine.SeqVar_Object", teleport->outer, "TeleportTarget");
    CHECK(pawn && object_var);
    if (!pawn || !object_var) return;
    CHECK_EQ(w.adopt_streamed_level(nullptr, {pawn}), 1u);
    put(object_var, "ObjValue", pawn);

    // Keep the placed Destination link, and use the singular Target connector
    // without filling the reflected Targets array, as on placed export 1526.
    int target_pin = -1;
    const auto links = get<ScriptArray>(teleport, "VariableLinks");
    for (int i = 0; i < links.num; ++i) {
        Struct* layout = nullptr;
        const auto* row = link(teleport, "VariableLinks", i, &layout);
        const auto* desc = member(layout, "LinkDesc");
        if (row && desc && str_get(*reinterpret_cast<const ScriptArray*>(row + desc->offset)) == "Target")
            target_pin = i;
    }
    CHECK(target_pin >= 0);
    if (target_pin < 0) return;
    variable(teleport, target_pin, "Target", object_var, false);
    const Vec3 from{120, 310, 560};
    const Rot3 facing{0, 2048, 0};
    const Vec3 goal = w.get_vec(destination, "Location");
    const Rot3 rotation = w.get_rot(destination, "Rotation");
    for (const bool update_rotation : {true, false}) {
        w.set_vec(pawn, "Location", from);
        w.set_rot(pawn, "Rotation", facing);
        put_bool(teleport, "bUpdateRotation", update_rotation);
        CHECK(k.activate_input(teleport, 0));
        const auto got = w.get_vec(pawn, "Location");
        CHECK_EQ(got.x, goal.x);
        CHECK_EQ(got.y, goal.y);
        CHECK_EQ(got.z, goal.z);
        CHECK_EQ(w.get_rot(pawn, "Rotation").yaw, update_rotation ? rotation.yaw : facing.yaw);
    }
    bool called = false;
    for (const auto& entry : k.trace_lines())
        called |= entry.second.find("handler OnTeleport ") != std::string::npos;
    CHECK(called);
    put_bool(teleport, "bCallHandler", false);
    w.set_vec(pawn, "Location", from);
    CHECK(k.activate_input(teleport, 0));
    CHECK_EQ(w.get_vec(pawn, "Location").x, from.x);
}

namespace {

// TV-0058 exercises the retail profile with authored objects and cooked
// functions. Only the unit fixtures seed state or replace external callbacks.
struct Tv58RetailProfile {
    bool previous = retail_extent_enabled();
    Tv58RetailProfile() { set_retail_extent(true); }
    ~Tv58RetailProfile() { set_retail_extent(previous); }
};

struct Tv58Level : Fixture {
    const Package* package = nullptr;

    bool load_level(const char* name) {
        const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
        if (!dir || !*dir) {
            amrtest::skip("AMR_W1_FIGHT_PACKAGES is not set");
            return false;
        }
        auto p = Package::load_file(std::string(dir) + "/" + name + ".upk", nullptr);
        CHECK(p);
        if (!p) return false;
        package = p.get();
        CHECK(load(std::move(p)));
        if (ok) register_kismet_natives(*vm, *world, false);
        return ok;
    }

    Object* at(int id) { return lk.resolve(package, id); }
};

struct Tv58Player {
    Object* pc;
    Object* pawn;
    Object* input;

    explicit Tv58Player(Fixture& f)
        : pc(f.make("AliceGame.AlicePlayerController", nullptr, "TV58Controller")),
          pawn(f.make("AliceGame.AlicePawn", nullptr, "TV58Pawn")),
          input(f.make("AliceGame.AlicePlayerInput", pc, "TV58Input")) {
        CHECK(pc && pawn && input);
        CHECK_EQ(f.world->adopt_streamed_level(nullptr, {pc, pawn}), 2u);
        put(pc, "PlayerInput", input);
        put(pc, "Pawn", pawn);
        put(pc, "MyAlicePawn", pawn);
        put(pawn, "Controller", pc);
        put(pc, "Role", uint8_t(3));
        put_bool(pawn, "bMovable", true);
    }

    void state(Fixture& f, const char* name) const {
        auto* s = f.lk.find(std::string("AliceGame.AlicePlayerController.") + name);
        CHECK(s && s->kind == ObjKind::State);
        f.vm->state_of(pc).state = s ? static_cast<State*>(s) : nullptr;
    }
};

constexpr Vec3 tv58_pad_node{-165404.0625f, -77081.8671875f, -121375.2109375f};
constexpr Vec3 tv58_npc_node{-150291.8125f, -88074.765625f, -131043.25f};
constexpr float tv58_shadow_x = -148139.21875f;

void tv58_graph(const char* package, int op, int serial, float delay, int target,
                int dest_var, int dest, Vec3 point, int yaw) {
    if (skip_if_no_data()) return;
    Tv58Level f;
    if (!f.load_level(package)) return;
    Tv58RetailProfile profile;
    Tv58Player p(f);
    auto* action = f.at(op);
    CHECK(action && action->cls->path() == "Engine.SeqAct_Teleport");
    CHECK_EQ(f.package->exports()[op - 1].serial_offset, serial);
    Struct* layout = nullptr;
    const auto* row = link(action, "InputLinks", 0, &layout);
    float observed;
    std::memcpy(&observed, row + member(layout, "ActivateDelay")->offset, sizeof observed);
    CHECK_EQ(observed, delay);
    auto& k = *f.world->kismet();
    CHECK(k.adopt_sequence(action->outer, nullptr));
    auto linked = [&](const char* caption) -> Object* {
        const auto count = get<ScriptArray>(action, "VariableLinks").num;
        for (int i = 0; i < count; ++i) {
            Struct* type = nullptr;
            const auto* entry = link(action, "VariableLinks", i, &type);
            const auto& desc = *reinterpret_cast<const ScriptArray*>(entry + member(type, "LinkDesc")->offset);
            if (str_get(desc) != caption) continue;
            const auto& vars = *reinterpret_cast<const ScriptArray*>(entry + member(type, "LinkedVariables")->offset);
            CHECK_EQ(vars.num, 1);
            return vars.num == 1 ? *static_cast<Object**>(vars.data) : nullptr;
        }
        return nullptr;
    };
    CHECK(linked("Target") == f.at(target));
    CHECK(linked("Destination") == f.at(dest_var));
    CHECK(get<Object*>(f.at(dest_var), "ObjValue") == f.at(dest));
    CHECK(get_bool(f.at(target), "bAllPlayers"));
    CHECK(get_bool(action, "bCallHandler") && get_bool(action, "bUpdateRotation"));
    CHECK(get_bool(action, "bAutoActivateOutputLinks"));
    check_far_move_location(*f.world, f.at(dest), point);
    const auto rot = f.world->get_rot(f.at(dest), "Rotation");
    CHECK_EQ(rot.pitch, 0);
    CHECK_EQ(rot.roll, 0);
    CHECK_EQ(rot.yaw, yaw);
    CHECK(k.activate_input(action, 0));
    check_far_move_location(*f.world, p.pawn, point);
    CHECK_EQ(f.world->get_rot(p.pc, "Rotation").yaw, yaw);
    CHECK(get_bool(p.pc, "bSetViewTargetImmediately"));
    CHECK(f.world->event_errors().empty());
}

void tv58_physics(uint8_t old_mode, uint8_t new_mode, bool cleared) {
    auto* f = ready();
    if (!f) return;
    Tv58RetailProfile profile;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "TV58PhysicsPawn");
    const Vec3 v{7, -4, 2870}, a{3, 1, 0};
    put(pawn, "Physics", old_mode);
    put(pawn, "Velocity", v);
    put(pawn, "Acceleration", a);
    CHECK_EQ(actor_set_physics(*f->world, pawn, new_mode), old_mode != new_mode);
    CHECK_EQ(get<uint8_t>(pawn, "Physics"), new_mode);
    const auto vel = get<Vec3>(pawn, "Velocity"), accel = get<Vec3>(pawn, "Acceleration");
    CHECK_EQ(vel.x, cleared ? 0.f : v.x);
    CHECK_EQ(vel.y, cleared ? 0.f : v.y);
    CHECK_EQ(vel.z, cleared ? 0.f : v.z);
    CHECK_EQ(accel.x, cleared ? 0.f : a.x);
    CHECK_EQ(accel.y, cleared ? 0.f : a.y);
    CHECK_EQ(accel.z, cleared ? 0.f : a.z);
}

}  // namespace

TEST(w1_tv0058_G01) { tv58_graph("Chapter1_W1_VoT_04_S", 1526, 1248735, 0.1f, 1587, 1576, 1394, tv58_pad_node, -7628); }
TEST(w1_tv0058_G02) { tv58_graph("Chapter1_W1_VoT_05_NPC", 1753, 1809542, 0.5f, 1818, 1801, 1513, tv58_npc_node, -288); }
TEST(w1_tv0058_F01) { tv58_physics(17, 1, false); }
TEST(w1_tv0058_F02) { tv58_physics(2, 1, false); }
TEST(w1_tv0058_F03) { tv58_physics(1, 1, false); }
TEST(w1_tv0058_F04) { tv58_physics(17, 0, true); }
TEST(w1_tv0058_F05) { tv58_physics(2, 5, true); }
TEST(w1_tv0058_F06) { tv58_physics(0, 0, false); }

namespace {

void tv58_probe_function(Fixture& f, Function* fn, NativeFn probe) {
    CHECK(fn);
    if (!fn) return;
    CHECK(f.vm->register_native(fn->path(), probe));
    fn->func_flags |= FUNC_Native;
    fn->script.clear();
}

struct Tv58Landing {
    std::vector<std::string> events;
    uint8_t mode = 255;
};

Tv58Landing tv58_landing;

void tv58_landed(Vm& vm, Frame& frame, Object* pawn, uint8_t*) {
    Vec3 normal;
    vm.get_struct(frame, &normal, sizeof normal);
    CHECK(vm.get_object(frame) == nullptr);
    vm.finish(frame);
    CHECK_EQ(normal.x, 0.f);
    CHECK_EQ(normal.y, 0.f);
    CHECK_EQ(normal.z, 1.f);
    tv58_landing.mode = vm.world->get_byte(pawn, "Physics");
    tv58_landing.events.emplace_back("Landed");
}

void tv58_sm_landed(Vm& vm, Frame& frame, Object*, uint8_t*) {
    vm.finish(frame);
    tv58_landing.events.emplace_back("OnSMLaned");
}

void tv58_seed_pad(Fixture& f, const Tv58Player& p, bool on_pad, bool jumping, uint8_t mode) {
    put(p.pc, "AliceShadowModePos_X", tv58_shadow_x);
    put_bool(p.pawn, "bIsJumping", jumping);
    put(p.pawn, "OldAirControl", 0.125f);
    put(p.pawn, "AirControl", 0.75f);
    put_bool(p.pawn, "bInJumpPad", on_pad);
    put(p.pawn, "Physics", mode);
}

void tv58_cinematic(const char* initial, uint8_t mode, bool enable, bool jumping, bool reset,
                    const char* expected, uint8_t expected_mode, bool ended) {
    if (skip_if_no_data()) return;
    Tv58Level f;
    if (!f.load_level("Chapter1_W1_VoT_04_S")) return;
    Tv58RetailProfile profile;
    Tv58Player p(f);
    p.state(f, initial);
    const bool on_pad = std::strcmp(initial, "PlayerJumpPad") == 0;
    tv58_seed_pad(f, p, on_pad, jumping, mode);
    auto* cinema = f.at(1530);
    CHECK(cinema);
    auto& w = *f.world;
    auto& k = *w.kismet();
    CHECK(k.adopt_sequence(cinema->outer, nullptr));
    put_bool(p.pc, "bCinematicMode", !enable);
    tv58_landing = {};
    tv58_probe_function(f, f.vm->find_function(p.pawn, names().make("Landed")), tv58_landed);
    tv58_probe_function(f, f.vm->find_function(p.pc, names().make("OnSMLaned")), tv58_sm_landed);

    // C05 is explicitly counterfactual. Change only the first actual at the
    // cooked 290 call (host 426), retaining both cooked default expressions.
    if (!reset) {
        auto* fn = f.vm->find_function(p.pc, names().make("SetCinematicMode"), true);
        CHECK(fn && fn->script.size() > 438);
        CHECK_EQ(fn->script[435], EX_True);
        CHECK_EQ(fn->script[436], EX_EmptyParmValue);
        CHECK_EQ(fn->script[437], EX_EmptyParmValue);
        fn->script[435] = EX_False;
    }
    CHECK(k.activate_input(cinema, enable ? 0 : 1));
    CHECK(names().str(f.vm->state_of(p.pc).state->name) == expected);
    CHECK_EQ(get_bool(p.pc, "bCinematicMode"), enable);
    CHECK_EQ(get<uint8_t>(p.pawn, "Physics"), expected_mode);
    CHECK_EQ(get_bool(p.pawn, "bInJumpPad"), on_pad && !ended);
    if (on_pad) CHECK_EQ(get<float>(p.pawn, "AirControl"), ended ? 0.125f : 0.75f);
    if (enable && jumping) CHECK(!get_bool(p.pawn, "bIsJumping"));
    CHECK_EQ(get<float>(p.pc, "AliceShadowModePos_X"), tv58_shadow_x);
    const std::vector<std::string> landing = enable ? std::vector<std::string>{"Landed", "OnSMLaned"}
                                                    : std::vector<std::string>{};
    CHECK(tv58_landing.events == landing);
    if (enable) CHECK_EQ(tv58_landing.mode, expected_mode);
    CHECK(w.event_errors().empty());
}

void tv58_handoff(int passes, bool check_order) {
    if (skip_if_no_data()) return;
    Tv58Level f;
    if (!f.load_level("Chapter1_W1_VoT_04_S")) return;
    Tv58RetailProfile profile;
    Tv58Player p(f);
    p.state(f, "PlayerJumpPad");
    tv58_seed_pad(f, p, true, true, 2);
    auto* fade = f.at(1506);
    auto* back = f.at(1505);
    auto* teleport = f.at(1526);
    auto* cinema = f.at(1530);
    auto& w = *f.world;
    auto& k = *w.kismet();
    CHECK(k.adopt_sequence(fade->outer, nullptr));
    k.set_trace(true);
    put(fade, "FadeTime", 1.f);
    CHECK(k.activate_input(fade, 0));
    k.tick(1.f);  // Fade update publishes Finished.
    CHECK_EQ(get<int32_t>(cinema, "ActivateCount"), 0);
    k.tick(1.f / 30.f);  // Finished is consumed, queues the delay at full duration.
    CHECK_EQ(get<int32_t>(cinema, "ActivateCount"), 1);
    CHECK_EQ(get<int32_t>(teleport, "ActivateCount"), 0);
    CHECK(get_bool(p.pc, "bCinematicMode"));
    CHECK(names().str(f.vm->state_of(p.pc).state->name) == "PlayerWalking");
    CHECK(!get_bool(p.pawn, "bInJumpPad"));
    CHECK_EQ(get<float>(p.pawn, "AirControl"), 0.125f);
    CHECK_EQ(get<uint8_t>(p.pawn, "Physics"), 2);
    for (int i = 0; i < passes; ++i) k.tick(1.f / 30.f);
    CHECK_EQ(get<int32_t>(teleport, "ActivateCount"), passes == 3 ? 1 : 0);
    if (passes == 3) {
        CHECK_EQ(get<int32_t>(back, "ActivateCount"), 1);
        CHECK_EQ(get<int32_t>(cinema, "ActivateCount"), 2);
        CHECK(!get_bool(p.pc, "bCinematicMode"));
        CHECK_EQ(get<uint8_t>(p.pawn, "Physics"), 1);
        check_far_move_location(w, p.pawn, tv58_pad_node);
        CHECK_EQ(get<float>(p.pc, "AliceShadowModePos_X"), tv58_shadow_x);
    }

    if (check_order) {
        size_t index = 0;
        const char* ordered[] = {
            "\"Finished\" -> Engine.SeqAct_Teleport", "\"Finished\" -> Engine.SeqAct_ToggleCinematicMode",
            "handler OnToggleCinematicMode ", "handler OnTeleport ",
            "\"Out\" -> Engine.SeqAct_CameraFade", "\"Out\" -> Engine.SeqAct_ToggleCinematicMode",
            "handler OnToggleCinematicMode ",
        };
        for (const auto& entry : k.trace_lines())
            if (index < std::size(ordered) && entry.second.find(ordered[index]) != std::string::npos) ++index;
        CHECK_EQ(index, std::size(ordered));
        auto* move = f.vm->find_function(p.pc, names().make("PlayerMove"));
        CHECK_EQ(move->export_index + 1, 5552);
        CHECK(w.event_parms(p.pc, "PlayerMove", {}));
        CHECK_EQ(w.get_vec(p.pawn, "Location").x, tv58_pad_node.x);
    }
    CHECK(w.event_errors().empty());
}

}  // namespace

TEST(w1_tv0058_C01) { tv58_cinematic("PlayerJumpPad", 17, true, true, true, "PlayerWalking", 17, true); }
TEST(w1_tv0058_C02) { tv58_cinematic("PlayerJumpPad", 2, true, false, true, "PlayerWalking", 2, true); }
TEST(w1_tv0058_C03) { tv58_cinematic("PlayerJumpPad", 2, false, false, true, "PlayerWalking", 1, true); }
TEST(w1_tv0058_C04) { tv58_cinematic("PlayerWalking", 2, false, false, true, "PlayerWalking", 1, false); }
TEST(w1_tv0058_C05) { tv58_cinematic("PlayerJumpPad", 17, true, true, false, "PlayerJumpPad", 17, false); }
TEST(w1_tv0058_C06) { tv58_cinematic("Dead", 2, true, false, true, "Dead", 2, false); }
TEST(w1_tv0058_C07) { tv58_cinematic("PlayerRoll", 14, false, false, true, "PlayerRoll", 14, false); }
TEST(w1_tv0058_D01) { tv58_handoff(0, false); }
TEST(w1_tv0058_D02) { tv58_handoff(1, false); }
TEST(w1_tv0058_D03) { tv58_handoff(2, false); }
TEST(w1_tv0058_D04) { tv58_handoff(3, false); }
TEST(w1_tv0058_T01) { tv58_handoff(3, true); }

namespace {

struct Tv58TeleportProbe {
    NativeFn location = nullptr;
    NativeFn rotation = nullptr;
    Object* pawn = nullptr;
    Vec3 requested{};
    std::optional<Vec3> adjusted;
    std::vector<std::string> events;
};
Tv58TeleportProbe tv58_teleport_probe;

void tv58_location(Vm& vm, Frame& frame, Object* self, uint8_t* result) {
    auto replay = frame;  // Observe the cooked value without consuming the production frame.
    Vec3 requested;
    vm.get_struct(replay, &requested, sizeof requested);
    check_far_move_location(*vm.world, self, {-148139.21875f, -83200.f, -128950.f});
    CHECK_EQ(requested.x, tv58_teleport_probe.requested.x);
    CHECK_EQ(requested.y, tv58_teleport_probe.requested.y);
    CHECK_EQ(requested.z, tv58_teleport_probe.requested.z);
    tv58_teleport_probe.events.emplace_back("SetLocation");
    if (tv58_teleport_probe.adjusted) {
        // P02 supplies the world's accepted candidate as an input.
        vm.get_struct(frame, &requested, sizeof requested);
        vm.finish(frame);
        vm.world->set_vec(self, "Location", *tv58_teleport_probe.adjusted);
        if (result) *result = 1;
    } else {
        tv58_teleport_probe.location(vm, frame, self, result);
    }
}

void tv58_rotation(Vm& vm, Frame& frame, Object* self, uint8_t* result) {
    tv58_teleport_probe.events.emplace_back(self == tv58_teleport_probe.pawn
        ? "SetPawnRotation" : "SetControllerRotation");
    tv58_teleport_probe.rotation(vm, frame, self, result);
}

void tv58_effect(Vm& vm, Frame& frame, Object*, uint8_t*) {
    CHECK(!vm.get_bool(frame));
    CHECK(vm.get_bool(frame));
    vm.finish(frame);
    tv58_teleport_probe.events.emplace_back("PlayTeleportEffect");
}

void tv58_client_rotation(Vm& vm, Frame& frame, Object*, uint8_t*) {
    Rot3 rot;
    vm.get_struct(frame, &rot, sizeof rot);
    vm.get_bool(frame);
    vm.finish(frame);
    CHECK_EQ(rot.yaw, -7628);
    tv58_teleport_probe.events.emplace_back("ClientSetRotation");
}

void tv58_null_notification(Vm& vm, Frame& frame, Object*, uint8_t*) {
    CHECK(vm.get_object(frame) == nullptr);
    vm.finish(frame);
    tv58_teleport_probe.events.emplace_back("OnTeleport_None");
}

void tv58_placement(unsigned vector) {
    if (skip_if_no_data()) return;
    Tv58Level f;
    if (!f.load_level("Chapter1_W1_VoT_04_S")) return;
    Tv58RetailProfile profile;
    Tv58Player p(f);
    const bool adjusted = vector == 2, rejected = vector == 3, missing = vector == 4;
    const bool turn = vector != 5, possessed = vector != 6;
    const Vec3 from{-148139.21875f, -83200.f, -128950.f}, velocity{7, -4, 2870};
    const Vec3 raw = adjusted || rejected ? tv58_npc_node : tv58_pad_node;
    const Vec3 accepted = adjusted ? Vec3{raw.x, raw.y, raw.z + 24.f} : raw;
    auto* action = f.at(1526);
    auto* node = f.at(1394);
    auto& w = *f.world;
    auto& k = *w.kismet();
    CHECK(k.adopt_sequence(action->outer, nullptr));
    put<Object*>(f.at(1576), "ObjValue", missing ? nullptr : node);
    put_bool(action, "bUpdateRotation", turn);
    put<Object*>(p.pawn, "Controller", possessed ? p.pc : nullptr);
    put(p.pc, "AliceShadowModePos_X", tv58_shadow_x);
    w.set_vec(node, "Location", raw);
    w.set_vec(p.pawn, "Location", from);
    w.set_vec(p.pawn, "Velocity", velocity);
    w.set_rot(p.pawn, "Rotation", {0, 2048, 0});
    w.set_rot(p.pc, "Rotation", {0, 4096, 0});
    put_bool(p.pawn, "bCollideWorld", true);

    // Check an actual rejected checked move, not an unswept Location write.
    FarMoveTestCollision collision;
    collision.blocked_at_and_above = rejected ? raw.z - 200.f : 30000.f;
    struct CollisionScope {
        CollisionWorld* previous = movement_collision();
        ~CollisionScope() { set_collision_world(previous); }
    } scope;
    set_collision_world(&collision);

    tv58_teleport_probe = {};
    auto& probe = tv58_teleport_probe;
    probe.pawn = p.pawn;
    probe.requested = raw;
    if (adjusted) probe.adjusted = accepted;
    auto bind = [&](const char* name, NativeFn wrapper, NativeFn& original) {
        auto* fn = f.vm->find_function(p.pawn, names().make(name));
        CHECK(fn);
        original = f.vm->native_of(fn);
        CHECK(original);
        CHECK(f.vm->register_native(fn->path(), wrapper));
    };
    bind("SetLocation", tv58_location, probe.location);
    bind("SetRotation", tv58_rotation, probe.rotation);
    tv58_probe_function(f, f.vm->find_function(p.pawn, names().make("PlayTeleportEffect")), tv58_effect);
    tv58_probe_function(f, f.vm->find_function(p.pc, names().make("ClientSetRotation")), tv58_client_rotation);
    tv58_probe_function(f, f.vm->find_function(p.pc, names().make("OnTeleport")), tv58_null_notification);
    CHECK(w.event_parms(p.pawn, "OnTeleport", [&](Function* fn, uint8_t* parms) {
        std::memcpy(parms + fn->find_prop(names().make("Action"))->offset, &action, sizeof action);
    }));
    const bool success = !missing && !rejected;
    check_far_move_location(w, p.pawn, success ? accepted : from);
    CHECK_EQ(w.get_rot(p.pawn, "Rotation").yaw, success && turn ? -7628 : 2048);
    CHECK_EQ(w.get_rot(p.pc, "Rotation").yaw, success && turn && possessed ? -7628 : 4096);
    const auto v = w.get_vec(p.pawn, "Velocity");
    CHECK_EQ(v.x, velocity.x);
    CHECK_EQ(v.y, velocity.y);
    CHECK_EQ(v.z, velocity.z);
    CHECK_EQ(get<float>(p.pc, "AliceShadowModePos_X"), tv58_shadow_x);
    std::vector<std::string> expected;
    if (!missing) expected.emplace_back("SetLocation");
    if (success) {
        expected.emplace_back("PlayTeleportEffect");
        if (turn) {
            expected.emplace_back("SetPawnRotation");
            if (possessed) {
                expected.emplace_back("SetControllerRotation");
                expected.emplace_back("ClientSetRotation");
            }
        }
    }
    if (possessed) expected.emplace_back("OnTeleport_None");
    CHECK(probe.events == expected);
    if (!missing && !adjusted) CHECK(collision.fits > 0);
    CHECK(w.event_errors().empty());
}

void tv58_lateral(unsigned vector) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    Tv58RetailProfile profile;
    Tv58Player p(f);
    p.state(f, vector == 1 || vector == 3 ? "PlayerWalking" : "PlayerJumpPad");
    tv58_seed_pad(f, p, vector == 2 || vector == 4, false, 2);
    const Vec3 center{vector == 4 ? tv58_shadow_x : tv58_pad_node.x, tv58_pad_node.y, -121279.546875f};
    auto& w = *f.world;
    w.set_vec(p.pawn, "Location", center);
    put_bool(p.pawn, "bJustTeleported", false);
    auto* fn = f.vm->find_function(p.pc, names().make("PlayerMove"));
    const bool live_walking = vector == 1 || vector == 3;
    CHECK_EQ(fn->export_index + 1, live_walking ? 5552 : 6430);
    if (vector == 3) {
        // A deliberate stale-call control, never used by the live dispatcher.
        fn = static_cast<Function*>(f.lk.find("AliceGame.AlicePlayerController.PlayerJumpPad.PlayerMove", "Function"));
        CHECK(fn && fn->export_index + 1 == 6430);
    }
    std::vector<uint8_t> parms(fn->props_size);
    const float dt = 1.f / 30.f;
    std::memcpy(parms.data() + fn->find_prop(names().make("DeltaTime"))->offset, &dt, sizeof dt);
    f.vm->call(p.pc, fn, parms.data());
    const bool corrected = vector == 2 || vector == 3;
    check_far_move_location(w, p.pawn, {corrected ? tv58_shadow_x : center.x, center.y, center.z});
    CHECK_EQ(get_bool(p.pawn, "bJustTeleported"), corrected);
}

// The lab vector is a local geometric observation, not a FindSpot verdict.
// Test terrain and the local non-terrain subset through distinct queries.
void tv58_tutorial_geometry(Vec3 extent, float gap) {
    if (skip_if_no_data()) return;
    Tv58Level f;
    if (!f.load_level("Chapter1_W1_VoT_05")) return;
    CollisionGeometry geometry;
    std::string error;
    char path[] = "/tmp/amr-tv0058-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    CollisionGeometry packer;
    const auto& name = f.package->name();
    const std::vector<std::string> sources{name};
    const std::vector<uint8_t> key(32, 58);
    const bool ready = packer.cook_level_instanced(path, f.lk, name, key, sources, &error) &&
                       geometry.load_level_cooked(path, f.lk, key, sources, &error, 3);
    unlink(path);
    if (!ready) std::puts(error.c_str());
    CHECK(ready);
    if (!ready) return;
    CollisionHit terrain;
    LineTraceQuery filter;
    filter.accept = [](const void*, Object*, Object*, CollisionSource s) { return s == CollisionSource::Terrain; };
    const Vec3 top{tv58_npc_node.x, tv58_npc_node.y, tv58_npc_node.z + 500.f};
    const Vec3 bottom{tv58_npc_node.x, tv58_npc_node.y, tv58_npc_node.z - 500.f};
    terrain = geometry.line_trace(top, bottom, {}, nullptr, -2.f, false, SweepContact::Any, nullptr, &filter);
    CHECK(terrain.hit);
    CHECK_NEAR(terrain.location.z, -131100.28723145f, 0.02f);
    CHECK_NEAR(tv58_npc_node.z - extent.z - terrain.location.z, gap, 0.02f);
    filter.accept = [](const void*, Object*, Object*, CollisionSource s) { return s != CollisionSource::Terrain; };
    CHECK(!geometry.line_trace(tv58_npc_node, tv58_npc_node, extent, nullptr, -2.f,
                               false, SweepContact::Any, nullptr, &filter).hit);
}

}  // namespace

TEST(w1_tv0058_P01) { tv58_placement(1); }
TEST(w1_tv0058_P02) { tv58_placement(2); }
TEST(w1_tv0058_P03) { tv58_placement(3); }
TEST(w1_tv0058_P04) { tv58_placement(4); }
TEST(w1_tv0058_P05) { tv58_placement(5); }
TEST(w1_tv0058_P06) { tv58_placement(6); }
TEST(w1_tv0058_J01) { tv58_lateral(1); }
TEST(w1_tv0058_J02) { tv58_lateral(2); }
TEST(w1_tv0058_J03) { tv58_lateral(3); }
TEST(w1_tv0058_J04) { tv58_lateral(4); }
TEST(w1_tv0058_N01) { tv58_tutorial_geometry({34, 34, 79}, -21.96276855f); }
TEST(w1_tv0058_N02) { tv58_tutorial_geometry({17, 17, 39.5f}, 17.53723145f); }

namespace {

// TV-0059, transcribed from exchange/tests/TV-0059.json. Fake hits in
// semantic cases are the vector's specified inputs, not a replay aid.
constexpr Vec3 tv59_slide_normal{.27060163f, -.27059633f, .92387891f};
constexpr Vec3 tv59_center{-164607.28125f, -77796.828125f, -121839.1328125f};
constexpr Vec3 tv59_input_velocity{300, -300, -100};

void tv59_vec(Vec3 actual, Vec3 expected, float tolerance = .002f) {
    CHECK_NEAR(actual.x, expected.x, tolerance);
    CHECK_NEAR(actual.y, expected.y, tolerance);
    CHECK_NEAR(actual.z, expected.z, tolerance);
}
Vec3 tv59_scale(Vec3 v, float scale) { return {v.x * scale, v.y * scale, v.z * scale}; }

struct Tv59Collision : GeometryCollisionWorld {
    struct Move { Vec3 delta; };
    std::vector<Move> moves;
    SweepHit line{};
    SweepHit forward{};
    Vec3 floor_delta{};
    Vec3 floor_extent{};
    Vec3 forward_extent{};
    int lines = 0;
    int fits = 0;
    bool force_miss = false;
    bool material = false;
    bool complex = false;
    World* world = nullptr;
    Object* pawn = nullptr;
    uint8_t switch_on_sweep = 0;
    int stop_after = -1;

    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent,
                    SweepHit* hit, const Object*, float, bool, SweepContact,
                    const LineTraceQuery* query) override {
        ++lines;
        floor_delta = {end.x - start.x, end.y - start.y, end.z - start.z};
        floor_extent = extent;
        material = query && query->material;
        complex = query && query->complex;
        if (!line.hit || force_miss) return false;
        *hit = line;
        hit->location = {start.x + floor_delta.x * hit->time, start.y + floor_delta.y * hit->time,
                         start.z + floor_delta.z * hit->time};
        return true;
    }

    bool sweep_cylinder(const Vec3& start, const Vec3& end, float radius, float height, SweepHit* hit,
                        const Vec3* delta, const LineTraceQuery* query) override {
        const auto d = delta ? *delta : Vec3{end.x - start.x, end.y - start.y, end.z - start.z};
        moves.push_back({d});
        forward_extent = query && query->retail_move_extent
            ? retail_movement_extent(radius, height) : Vec3{radius, radius, height};
        if (switch_on_sweep) world->set_byte(pawn, "Physics", switch_on_sweep);
        if (!forward.hit || (stop_after >= 0 && int(moves.size()) > stop_after)) return false;
        *hit = forward;
        hit->location = {start.x + d.x * hit->time, start.y + d.y * hit->time, start.z + d.z * hit->time};
        return true;
    }
    bool point_check(const Vec3&, const Vec3&, SweepHit*, bool, const CollisionActorFilter*) const override {
        ++const_cast<Tv59Collision*>(this)->fits;
        return false;
    }
};

struct Tv59CollisionScope {
    CollisionWorld* previous = collision_world();
    explicit Tv59CollisionScope(CollisionWorld& current) { set_collision_world(&current); }
    ~Tv59CollisionScope() { set_collision_world(previous); }
};

struct Tv59Scene {
    Fixture& f;
    Tv58Player p;
    Object* surface;
    Object* component;
    Object* physical;
    Tv59Collision collision;
    Tv58RetailProfile profile;
    Tv59CollisionScope collision_scope;

    explicit Tv59Scene(Fixture& fixture)
        : f(fixture), p(f), surface(f.make("Engine.StaticMeshActor", nullptr, "TV59Surface")),
          component(f.make("Engine.StaticMeshComponent", surface, "TV59Mesh")),
          physical(f.make("Engine.PhysicalMaterial", nullptr, "TV59Physical")),
          collision_scope(collision) {
        register_anim_natives(*f.vm, *f.world);
        register_audio_natives(*f.vm, *f.world);
        register_ability_camera_natives(*f.vm);
        register_kismet_natives(*f.vm, *f.world, false);
        auto* cylinder = f.make("Engine.CylinderComponent", p.pawn, "TV59Cylinder");
        put(p.pawn, "CollisionComponent", cylinder);
        put(p.pawn, "CylinderComponent", cylinder);
        put(cylinder, "CollisionRadius", 34.f);
        put(cylinder, "CollisionHeight", 79.f);
        put(p.pawn, "Location", Vec3{0, 0, 200});
        put(p.pawn, "Physics", uint8_t(PHYS_Slide));
        put(p.pawn, "Floor", Vec3{0, 0, 1});
        put(p.pawn, "GroundSpeed", 1800.f);
        put(p.pawn, "AccelRate", 2048.f);
        put(p.pawn, "SlideFriction", .7f);
        put(p.pawn, "SlideSpeed", 1800.f);
        put(p.pawn, "SlideTurnSpeed", 5000.f);
        put(p.pawn, "SlideBoostSpeed", 1800.f);
        put(p.pawn, "SlideBrakeSpeed", .1f);
        put(p.pawn, "SlideMinSpeedToRotate", 10.f);
        put(p.pawn, "SlideTurnCorrectionTime", .1f);
        put(p.pawn, "SpeakRotateRate", 1.f);
        put(p.pawn, "WalkableFloorZ", .7f);
        put(p.pawn, "MaxStepHeight", 35.f);
        put(p.pawn, "PhysicsVolume", f.world->get_object(f.world->world_info(), "DefaultPhysicsVolume"));
        put(p.pc, "WorldInfo", f.world->world_info());
        put(p.pawn, "WorldInfo", f.world->world_info());
        put(physical, "Friction", .7f);
        put(component, "PhysMaterialOverride", physical);
        put_bool(physical, "bSlide", true);
        put_bool(surface, "bCanStepUpOn", true);
        put_bool(surface, "bCollideActors", true);
        put_bool(surface, "bWorldGeometry", true);
        collision.world = f.world.get();
        collision.pawn = p.pawn;
        collision.line = {true, 0.f, {}, tv59_slide_normal, surface, component, CollisionSource::Synthetic};
        p.state(f, "PlayerSlide");
    }
};

template <typename T>
void tv59_set_parm(Function* fn, uint8_t* parms, const char* field, T value) {
    const auto* p = fn->find_prop(names().make(field));
    CHECK(p && p->size() == sizeof(T));
    if (p && p->size() == sizeof(T)) std::memcpy(parms + p->offset, &value, sizeof value);
}

template <typename T>
T tv59_read(const Struct* type, const uint8_t* data, const char* field) {
    const auto* p = type->find_prop(names().make(field));
    T value{};
    CHECK(p && p->size() == sizeof(T));
    if (p && p->size() == sizeof(T)) std::memcpy(&value, data + p->offset, sizeof value);
    return value;
}

struct Tv59TraceResult {
    Object* actor = nullptr;
    Object* component = nullptr;
    Object* physical = nullptr;
    Object* material = nullptr;
    int32_t item = 0, level = 0;
    Name bone{};
    Vec3 location{}, normal{};
};

Tv59TraceResult tv59_trace(Tv59Scene& t, Vec3 start = {0, 0, 200}) {
    Tv59TraceResult result;
    CHECK(t.f.world->event_parms(t.p.pc, "Trace", [&](Function* fn, uint8_t* parms) {
        tv59_set_parm(fn, parms, "TraceStart", start);
        tv59_set_parm(fn, parms, "TraceEnd", Vec3{start.x, start.y, start.z - 129.f});
        tv59_set_parm(fn, parms, "Extent", Vec3{34, 34, 79});
        auto* actors = fn->find_prop(names().make("bTraceActors"));
        CHECK(actors);
        if (actors) bool_set(actors, parms + actors->offset, true);
        const auto* prop = fn->find_prop(names().make("HitInfo"));
        const auto* info = prop_struct_type(prop);
        if (info) tv59_set_parm(fn, parms, "HitNormal", Vec3{17,17,17});
        if (info) {
            if (const auto* physical = info->find_prop(names().make("PhysMaterial")))
                std::memcpy(parms + prop->offset + physical->offset, &t.physical, sizeof(Object*));
        }
    }, [&](Function* fn, const uint8_t* parms) {
        const auto* prop = fn->find_prop(names().make("HitInfo"));
        const auto* type = prop_struct_type(prop);
        CHECK(type);
        if (!type) return;
        const auto* info = parms + prop->offset;
        result.actor = tv59_read<Object*>(fn, parms, "ReturnValue");
        result.location = tv59_read<Vec3>(fn, parms, "HitLocation");
        result.normal = tv59_read<Vec3>(fn, parms, "HitNormal");
        result.material = tv59_read<Object*>(type, info, "Material");
        result.component = tv59_read<Object*>(type, info, "HitComponent");
        result.physical = tv59_read<Object*>(type, info, "PhysMaterial");
        result.item = tv59_read<int32_t>(type, info, "Item");
        result.level = tv59_read<int32_t>(type, info, "LevelIndex");
        result.bone = tv59_read<Name>(type, info, "BoneName");
    }, true));
    return result;
}

void tv59_material(int lane) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    auto* producer = f->make("Engine.PhysicalMaterial", nullptr, "TV59Producer");
    auto* wood = f->make("Engine.PhysicalMaterial", nullptr, "TV59Wood");
    auto* material = f->make("Engine.Material", nullptr, "TV59Material");
    auto* spare = f->make("Engine.Material", nullptr, "TV59Spare");
    put(material, "PhysMaterial", wood);
    put(spare, "PhysMaterial", t.physical);
    put(t.component, "PhysMaterialOverride", lane == 2 ? t.physical : nullptr);
    t.collision.line.material_interface = lane <= 6 ? material : nullptr;
    t.collision.line.producer_phys_material = lane <= 4 ? producer : nullptr;
    if (lane == 6) put(material, "PhysMaterial", static_cast<Object*>(nullptr));
    if (lane == 7) add_object(t.component, "Materials", nullptr);
    if (lane == 7 || lane == 5 || lane == 6) add_object(t.component, "Materials", spare);
    if (lane == 8) t.collision.line.component = get<Object*>(t.p.pawn, "CollisionComponent");
    if (lane == 8) add_object(t.component, "Materials", spare);
    if (lane == 10) t.collision.line.hit = false;
    const auto result = tv59_trace(t);
    const auto* expected = lane == 2 || lane == 7 ? t.physical
        : lane == 3 || lane == 4 ? producer : lane == 5 ? wood : nullptr;
    CHECK(result.physical == expected);
    CHECK_EQ(result.item, -1);
    CHECK_EQ(result.level, -1);
    CHECK(result.bone == Name{});
    CHECK(t.collision.material);
    if (lane == 10) {
        CHECK(!result.actor && !result.material && !result.component);
        tv59_vec(result.normal, {});
        tv59_vec(result.location, {});
    } else {
        CHECK(result.actor == t.surface && result.component == t.collision.line.component);
        CHECK(result.material == t.collision.line.material_interface);
    }
}

void tv59_flags(bool actors, bool info, int extra, bool ignore, uint32_t expected) {
    CHECK_EQ(retail_script_trace_flags(actors, info, extra, ignore), expected);
}

void tv59_times(float raw, bool accurate, bool kdop, float expected) {
    CHECK_NEAR(retail_trace_time(raw, 129.f, accurate, kdop), expected, 1e-6f);
}

bool tv59_on_slide(Tv59Scene& t) {
    bool result = false;
    CHECK(t.f.world->event_parms(t.p.pc, "IsOnSlidePlatform", {}, [&](Function* fn, const uint8_t* parms) {
        result = bool_get(fn->return_prop, parms + fn->return_prop->offset);
    }));
    return result;
}

void tv59_player_move(Tv59Scene& t) {
    const bool ok = t.f.world->event_parms(t.p.pc, "PlayerMove", [&](Function* fn, uint8_t* parms) {
        tv59_set_parm(fn, parms, "DeltaTime", 1.f / 60.f);
    });
    if (!ok) for (const auto& error : t.f.world->event_errors()) std::puts(error.first.c_str());
    CHECK(ok);
}

bool tv59_state(Tv59Scene& t, const char* expected) {
    const auto* state = t.f.vm->state_of(t.p.pc).state;
    return state && state->name == names().make(expected);
}

void tv59_track(int test) {
    if (skip_if_no_data()) return;
    Tv58Level f;
    if (!f.load_level("Chapter1_W1_VoT_04")) return;
    Tv59Scene t(f);
    auto* component = f.at(1641);
    auto* physical = f.at(1250);
    CHECK(get<Object*>(component, "PhysMaterialOverride") == physical);
    CHECK(get<Object*>(component, "StaticMesh") == f.at(1441));
    CHECK(get_bool(physical, "bSlide"));
    CHECK(component->outer == f.at(1491));
    Object* mesh = f.at(1441);
    CHECK_EQ(static_mesh_trace_section(mesh, 16), 0);
    CHECK_EQ(static_mesh_trace_section(mesh, 28), 0);
    CHECK(static_mesh_trace_slot(f.lk, mesh, 0) == f.at(556));
    for (const int id : {1641,1675,1679,1645,1658,1598,1599,1685,1686,1683,
                         1688,1689,1690,1687,1671,1609,1502,1509,1512})
        CHECK(get<Object*>(f.at(id), "PhysMaterialOverride") == physical);
    t.collision.line = {true, 0.f, {}, tv59_slide_normal, f.at(1491), component, CollisionSource::StaticMesh};
    if (test == 0) {
        auto hit = tv59_trace(t, tv59_center);
        CHECK(hit.actor == f.at(1491) && hit.component == component && hit.physical == physical);
        CHECK_EQ(t.collision.floor_delta.z, -129.f);
        tv59_vec(t.collision.floor_extent, {34,34,79});
        tv59_vec(hit.location, tv59_center);
    } else {
        put(t.p.pawn, "Location", tv59_center);
        put(t.p.pawn, "Physics", uint8_t(PHYS_Walking));
        put(t.p.pawn, "Base", f.at(1491));
        put(t.p.pawn, "Velocity", Vec3{201,-201,-50});
        put(t.p.pawn, "GroundSpeed", 400.f);
        t.p.state(f, "PlayerWalking");
        tv59_player_move(t);
        CHECK(tv59_state(t, "PlayerSlide"));
        CHECK_EQ(get<uint8_t>(t.p.pawn, "Physics"), PHYS_Slide);
        CHECK_EQ(get<float>(t.p.pawn, "GroundSpeed"), 400.f);
        CHECK(get<Object*>(t.p.pawn, "Base") == nullptr);
        tv59_vec(get<Vec3>(t.p.pawn, "Floor"), {0,0,1});
        tv59_vec(get<Vec3>(t.p.pawn, "Velocity"), {201,-201,-50});
        CHECK_EQ(get<uint8_t>(t.p.pawn, "PawnStance"), 5);
        CHECK_EQ(get<uint8_t>(t.p.pawn, "SlideState"), 0);
        CHECK(get_bool(t.p.pawn, "bForceDesiredRotation") && get_bool(t.p.pawn, "bRollToDesired"));
        CHECK_NEAR(get<float>(t.p.pawn, "SlideFriction"), .7f, 1e-6f);
        CHECK(get_bool(t.p.pc, "bCanControlWhenSlide") && get_bool(t.p.pc, "bCanJumpWhenSlide"));
        CHECK_EQ(t.collision.lines, 1);
    }
}

void tv59_input(float up, float right, Vec3 expected, bool miss = false) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    put(t.p.pawn, "Velocity", tv59_input_velocity);
    put_bool(t.p.pc, "bCanControlWhenSlide", true);
    put(t.p.input, "RawJoyUp", up);
    put(t.p.input, "RawJoyRight", right);
    t.collision.force_miss = miss;
    Vec3 accel{}, slope{};
    CHECK(f->world->event_parms(t.p.pc, "GetInputStrength", {}, [&](Function* fn, const uint8_t* parms) {
        accel = tv59_read<Vec3>(fn, parms, "ReturnValue");
        slope = tv59_read<Vec3>(fn, parms, "NewSlope");
    }));
    tv59_vec(accel, expected);
    CHECK_EQ(t.collision.lines, 1);
    if (miss) CHECK(tv59_state(t, "PlayerWalking"));
    else {
        tv59_vec(slope, {.27060163f,-.27059633f,-.07612109f}, .00002f);
        CHECK_EQ(get<float>(t.p.pawn, "GroundSpeed"), 1800.f);
        CHECK_EQ(get<float>(t.p.pawn, "InputJoyUp"), up);
        CHECK_EQ(get<float>(t.p.pawn, "InputJoyRight"), right);
    }
}

void tv59_control(int n) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    if (n == 2) {
        put(t.p.pawn, "Physics", uint8_t(PHYS_Walking));
        t.p.state(*f, "PlayerWalking");
        // The cooked predicate accepts the special move tested in its
        // first IsDoingSpecialMove call (host byte 48).
        const auto* firing = f->vm->find_function(t.p.pawn, names().make("IsMeleeFiring"));
        CHECK(firing && firing->script.size() > 49 && firing->script[48] == EX_ByteConst);
        if (firing && firing->script.size() > 49)
            put(t.p.pawn, "SpecialMove", firing->script[49]);
        tv59_player_move(t);
        CHECK(!tv59_state(t, "PlayerSlide"));
    } else if (n == 3) {
        put(t.p.pawn, "Physics", uint8_t(PHYS_Falling));
        put_bool(t.p.pc, "bCanControlWhenSlide", true);
        put_bool(t.p.pc, "bCanJumpWhenSlide", true);
        CHECK(!tv59_on_slide(t));
        CHECK_EQ(t.collision.lines, 0);
        CHECK(get_bool(t.p.pc, "bCanControlWhenSlide") && get_bool(t.p.pc, "bCanJumpWhenSlide"));
    } else if (n == 4) {
        auto* particle = f->lk.find_class("Engine.ParticleSystem")->cdo;
        put(t.p.pc, "SlideParticle", particle);
        put(t.p.pawn, "SlideFriction", .7f);
        put_bool(t.physical, "bSlide", false);
        put_bool(t.p.pc, "bCanControlWhenSlide", true);
        put_bool(t.p.pc, "bCanJumpWhenSlide", true);
        tv59_player_move(t);
        CHECK(tv59_state(t, "PlayerWalking"));
        CHECK(!get_bool(t.p.pc, "bCanControlWhenSlide") && !get_bool(t.p.pc, "bCanJumpWhenSlide"));
        CHECK_EQ(get<float>(t.p.pawn, "SlideFriction"), .7f);
        CHECK(get<Object*>(t.p.pc, "SlideParticle") == particle);
    } else if (n == 5) {
        auto* particle = f->lk.find_class("Engine.ParticleSystem")->cdo;
        put(t.p.pc, "SlideParticle", particle);
        put_bool(t.p.pc, "bCanControlWhenSlide", true);
        put_bool(t.p.pc, "bCanJumpWhenSlide", false);
        put(t.physical, "Friction", .2f);
        put(t.physical, "PhysicalMaterialProperty", static_cast<Object*>(nullptr));
        CHECK(tv59_on_slide(t));
        CHECK_EQ(get<float>(t.p.pawn, "SlideFriction"), .2f);
        CHECK(get<Object*>(t.p.pc, "SlideParticle") == particle);
        CHECK(get_bool(t.p.pc, "bCanControlWhenSlide") && !get_bool(t.p.pc, "bCanJumpWhenSlide"));
    } else if (n == 6) {
        put(t.p.pc, "Pawn", static_cast<Object*>(nullptr));
        tv59_player_move(t);
        CHECK(tv59_state(t, "Dead"));
    }
}

void tv59_facing(Vec3 velocity, Vec3 normal, Vec3 projected, bool sets_facing, int roll = 0) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    put(t.p.pawn, "Velocity", velocity);
    put_bool(t.p.pc, "bCanControlWhenSlide", true);
    t.collision.line.normal = normal;
    tv59_player_move(t);
    tv59_vec(get<Vec3>(t.p.pawn, "Velocity"), projected);
    CHECK_EQ(get_bool(t.p.pawn, "bDesiredRotationSet"), sets_facing);
    if (roll) {
        const auto rot = get<Rot3>(t.p.pawn, "DesiredRotation");
        CHECK_EQ(rot.pitch, 0);
        CHECK_EQ(rot.yaw, 0);
        CHECK_EQ(rot.roll, roll);
        CHECK(!get_bool(t.p.pawn, "bLockDesiredRotation"));
        CHECK(!get_bool(t.p.pawn, "bUnlockWhenReached"));
    }
}

void tv59_turn(int current, int target, float dt, int rate, int attempted) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    auto& w = *f->world;
    w.set_rot(t.p.pawn, "Rotation", {0,current,0});
    w.set_bool(t.p.pawn, "bForceDesiredRotation", true);
    w.set_bool(t.p.pawn, "bRollToDesired", true);
    CHECK(set_retail_desired_rotation(w, t.p.pawn, {0,target,0}, false, false, .1f));
    CHECK_EQ(w.get_rot(t.p.pawn, "RotationRate").yaw, rate);
    tick_desired_rotation(w, t.p.pawn, dt);
    CHECK_EQ(w.get_rot(t.p.pawn, "Rotation").yaw, attempted);
    CHECK(t.collision.moves.empty());
}

void tv59_velocity(Vec3 v, Vec3 a, float dt, float friction, float speed, float modifier,
                   Vec3 expected_v, Vec3 expected_delta) {
    const auto actual = slide_calc_velocity(v, a, dt, friction, speed * modifier, 2048.f * modifier);
    tv59_vec(actual, expected_v);
    tv59_vec(tv59_scale(actual, dt), expected_delta, .0002f);
}

void tv59_substeps(float dt, int iterations, std::initializer_list<float> expected, float leftover) {
    auto step = expected.begin();
    if (slide_can_dispatch(dt, iterations)) {
        while (dt > 0.f && iterations++ < 8) {
            const float length = slide_substep(dt);
            CHECK(step != expected.end());
            if (step != expected.end()) CHECK_NEAR(length, *step++, 1e-6f);
            dt -= length;
        }
    }
    CHECK(step == expected.end());
    CHECK_NEAR(dt, leftover, 1e-6f);
}

void tv59_drift(Vec3 normal, float friction, Vec3 expected) {
    tv59_vec(slide_floor_drift(normal, .7f, friction, -750.f, 1.f/60.f), expected, .0002f);
}

void tv59_floor(int n) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    auto& w = *f->world;
    put(t.p.pawn, "Velocity", Vec3{100,0,0});
    put(t.p.pawn, "SlideFriction", 0.f);
    put(t.p.pawn, "Acceleration", Vec3{0,0,0});
    put(t.p.pawn, "Base", t.surface);
    t.collision.line.normal = {0,0,1};
    if (n == 2) put(t.p.pawn, "Rotation", Rot3{0,0,6711});
    if (n == 3) {
        put(t.p.pawn, "Floor", tv59_slide_normal);
        put(t.p.pawn, "Velocity", Vec3{-50,50,0});
    }
    if (n == 4 || n == 5) {
        auto* wall = f->make("Engine.StaticMeshActor", nullptr, "TV59Wall");
        if (n == 5) put_bool(wall, "bCanStepUpOn", false);
        t.collision.forward = {true, .25f, {}, {-1,0,0}, wall, nullptr, CollisionSource::Brush};
        t.collision.stop_after = 1;
        put(t.p.pawn, "Velocity", n == 4 ? Vec3{1200,0,0} : Vec3{1200,500,0});
    }
    if (n == 6) t.collision.line.time = 5.f / 37.f;
    if (n == 8) t.collision.line.start_penetrating = true;
    if (n == 9) {
        put(t.p.pawn, "Velocity", Vec3{});
        put_bool(t.p.pawn, "bForceFloorCheck", false);
    }
    tick_pawn(w, t.p.pawn, .01f);
    const auto& moves = t.collision.moves;
    if (n == 1) {
        tv59_vec(t.collision.floor_delta, {0,0,-37});
        tv59_vec(t.collision.floor_extent, {34,34,79});
        tv59_vec(t.collision.forward_extent, {34.0340004f,34.0340004f,79});
    } else if (n == 2) tv59_vec(t.collision.floor_delta, {0,-22.2f,-29.6f}, .02f);
    else if (n == 3) {
        CHECK(!moves.empty());
        if (!moves.empty()) tv59_vec(moves[0].delta, {0,0,37});
    } else if (n == 4) {
        CHECK(moves.size() >= 4);
        if (moves.size() >= 4) {
            tv59_vec(moves[0].delta, {12,0,0});
            tv59_vec(moves[2].delta, {9,0,0});
        }
    } else if (n == 5) {
        CHECK(moves.size() >= 2);
        if (moves.size() >= 2) tv59_vec(moves[1].delta, {0,3.75f,0});
    } else if (n == 6 || n == 7) {
        CHECK_EQ(moves.size(), 2u);
        if (moves.size() == 2) tv59_vec(moves.back().delta, {0,0,n == 6 ? -2.85f : 2.15f});
        tv59_vec(w.get_vec(t.p.pawn, "Floor"), {0,0,1});
    } else if (n == 8) CHECK_EQ(moves.size(), 1u);
    else if (n == 9) CHECK(moves.empty() && t.collision.lines == 0);
}

}  // namespace

TEST(w1_tv0059_T01) { tv59_track(0); }
TEST(w1_tv0059_T02) { tv59_material(2); }
TEST(w1_tv0059_T03) { tv59_material(3); }
TEST(w1_tv0059_T04) { tv59_material(4); }
TEST(w1_tv0059_T05) { tv59_material(5); }
TEST(w1_tv0059_T06) { tv59_material(6); }
TEST(w1_tv0059_T07) { tv59_material(7); }
TEST(w1_tv0059_T08) { tv59_material(8); }
TEST(w1_tv0059_T09) { tv59_material(9); }
TEST(w1_tv0059_T10) { tv59_material(10); }
TEST(w1_tv0059_F01) { tv59_flags(true, true, 0, false, 0x28BF); }
TEST(w1_tv0059_F02) { tv59_flags(true, true, 8, false, 0x28DF); }
TEST(w1_tv0059_F03) { tv59_flags(true, false, 8, false, 0x20DF); }
TEST(w1_tv0059_F04) { tv59_flags(false, false, 0, false, 0x2086); }
TEST(w1_tv0059_F05) { tv59_flags(true, true, 15, true, 0x12A8DD); }
TEST(w1_tv0059_H01) { tv59_times(.01f, false, true, 0.f); }
TEST(w1_tv0059_H02) { tv59_times(.01f, true, true, .01f); }
TEST(w1_tv0059_H03) { tv59_times(.01f, false, false, .00224806f); }
TEST(w1_tv0059_H04) { tv59_times(.1f, false, true, .06899225f); }
TEST(w1_tv0059_H05) { tv59_times(0.f, true, true, 0.f); }
TEST(w1_tv0059_H06) { CHECK(retail_kdop_entry(-.2f,.1f,.8f,false) == KdopEntry::Reject); }
TEST(w1_tv0059_H07) { CHECK(retail_kdop_entry(-.1f,.4f,.4f,false) == KdopEntry::AgainstTravel); }
TEST(w1_tv0059_H08) { CHECK(retail_kdop_entry(-.2f,.1f,0.f,false) == KdopEntry::AgainstTravel); }
TEST(w1_tv0059_H09) { CHECK(retail_kdop_entry(-.01f,.5f,0.f,true) == KdopEntry::CloseAxis); }
TEST(w1_tv0059_H10) { CHECK(retail_kdop_entry(.25f,.5f,0.f,false) == KdopEntry::EntryAxis); }
TEST(w1_tv0059_K01) { tv59_track(1); }
TEST(w1_tv0059_K02) { tv59_control(2); }
TEST(w1_tv0059_K03) { tv59_control(3); }
TEST(w1_tv0059_K04) { tv59_control(4); }
TEST(w1_tv0059_K05) { tv59_control(5); }
TEST(w1_tv0059_K06) { tv59_control(6); }
TEST(w1_tv0059_K07) { tv59_input(0,0,{},true); }
TEST(w1_tv0059_I01) { tv59_input(0,0,{270.60163f,-270.59633f,-76.12109f}); }
TEST(w1_tv0059_I02) { tv59_input(-.5f,1,{736.57133945f,263.44338082f,-206.4193827f}); }
TEST(w1_tv0059_I03) { tv59_input(.8f,-.4f,{660.2679772f,-1060.2550452f,-185.7354596f}); }
TEST(w1_tv0059_I04) { tv59_input(1,0,{757.684564f,-757.669724f,-213.139052f}); }
TEST(w1_tv0059_P01) { tv59_facing({30,-30,0},tv59_slide_normal,{30,-30,0},true); }
TEST(w1_tv0059_P02) { tv59_facing({0,0,-200},tv59_slide_normal,{50.00062779f,-49.99964848f,-29.28955193f},true); }
TEST(w1_tv0059_P03) { tv59_facing({10,0,0},{},{10,0,0},false); }
TEST(w1_tv0059_R01) { tv59_facing({10,0,0},{0,0,1},{10,0,0},false); }
TEST(w1_tv0059_R02) { tv59_facing({100,0,0},{0,.6f,.8f},{100,0,0},true,6711); }
TEST(w1_tv0059_R03) { tv59_turn(0,3200,1.f/60.f,32000,533); }
TEST(w1_tv0059_R04) { tv59_turn(65000,1000,.02f,15360,65307); }
TEST(w1_tv0059_N01) { tv59_velocity(tv59_input_velocity,{270.60163f,-270.59633f,-76.12109f},1.f/60.f,.7f,1800,1,
                                     {304.53687487f,-304.53671746f,-101.09413152f},{5.07561458f,-5.07561196f,-1.68490219f}); }
TEST(w1_tv0059_N02) { tv59_velocity({100,0,0},{},.06f,.7f,1800,1,{93.7882f,0,0},{5.627292f,0,0}); }
TEST(w1_tv0059_N03) { tv59_velocity({10,0,0},{},.02f,.7f,1800,1,{},{}); }
TEST(w1_tv0059_N04) { tv59_velocity({},{10000,0,0},.02f,.7f,1800,1,{40.96f,0,0},{.8192f,0,0}); }
TEST(w1_tv0059_N05) { tv59_velocity({},{0,3000,4000},.02f,0,30,1,{0,18,24},{0,.36f,.48f}); }
TEST(w1_tv0059_N06) { tv59_velocity({},{0,2000,0},.05f,0,100,.5f,{0,50,0},{0,2.5f,0}); }
TEST(w1_tv0059_N07) {
    const Vec3 stored{60,0,0};
    const auto local = slide_zone_velocity(stored,{0,100,0},.02f);
    tv59_vec(stored,{60,0,0});
    tv59_vec(local,{60,50,0});
    tv59_vec(tv59_scale(local,.01f),{.6f,.5f,0},.0002f);
}
TEST(w1_tv0059_N08) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    put(t.p.pawn, "Controller", static_cast<Object*>(nullptr));
    put_bool(t.p.pawn, "bRunPhysicsWithNoController", false);
    put(t.p.pawn, "Velocity", Vec3{30,1,0});
    put(t.p.pawn, "Acceleration", Vec3{0,4,0});
    tick_pawn(*f->world,t.p.pawn,.02f);
    tv59_vec(get<Vec3>(t.p.pawn,"Velocity"),{});
    tv59_vec(get<Vec3>(t.p.pawn,"Acceleration"),{});
    CHECK(t.collision.moves.empty());
}
TEST(w1_tv0059_S01) { tv59_substeps(.1f,0,{.05f,.05f},0); }
TEST(w1_tv0059_S02) { tv59_substeps(.09f,0,{.045f,.045f},0); }
TEST(w1_tv0059_S03) { tv59_substeps(.1f,7,{.05f},.05f); }
TEST(w1_tv0059_S04) { tv59_substeps(.03f,8,{},.03f); }
TEST(w1_tv0059_S05) { tv59_substeps(.0002f,0,{},.0002f); }
TEST(w1_tv0059_G01) { tv59_drift(tv59_slide_normal,8,{}); }
TEST(w1_tv0059_G02) { tv59_drift(tv59_slide_normal,2,{.013021f,-.01302074f,-.00762749f}); }
TEST(w1_tv0059_G03) { tv59_drift(tv59_slide_normal,.25f,{.05208399f,-.05208297f,-.03050995f}); }
TEST(w1_tv0059_G04) { tv59_drift({.6f,0,.8f},2,{.025f,0,-.01875f}); }
TEST(w1_tv0059_G05) { tv59_drift({0,0,1},1,{}); }
TEST(w1_tv0059_G06) { tv59_drift({.8f,0,.6f},1,{}); }
TEST(w1_tv0059_L01) { tv59_floor(1); }
TEST(w1_tv0059_L02) { tv59_floor(2); }
TEST(w1_tv0059_L03) { tv59_floor(3); }
TEST(w1_tv0059_L04) { tv59_floor(4); }
TEST(w1_tv0059_L05) { tv59_floor(5); }
TEST(w1_tv0059_L06) { tv59_floor(6); }
TEST(w1_tv0059_L07) { tv59_floor(7); }
TEST(w1_tv0059_L08) { tv59_floor(8); }
TEST(w1_tv0059_L09) { tv59_floor(9); }
TEST(w1_tv0059_L10) { tv59_vec(slide_steep_nudge({.8f,0,.6f},35,4),{-16.72f,0,18.46f},.0002f); }

TEST(w1_tv0059_X01) {
    CHECK_NEAR(slide_unused_time(.02f,.04f,{2.5f,0,0},{10,0,0}),.05f,.00001f);
}
TEST(w1_tv0059_X02) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    t.collision.line.hit = false;
    put(t.p.pawn, "Velocity", Vec3{70,20,-40});
    put_bool(t.p.pawn, "bCanJump", true);
    put_bool(t.p.pawn, "bIsWalking", false);
    put_bool(t.p.pawn, "bIsCrouched", false);
    tick_pawn(*f->world,t.p.pawn,.02f);
    CHECK_EQ(get<uint8_t>(t.p.pawn,"Physics"),PHYS_Slide);
    CHECK_EQ(get<Vec3>(t.p.pawn,"Velocity").z,0.f);
}
TEST(w1_tv0059_X03) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    t.collision.forward = {true,.5f,{}, {-1,0,0},t.surface,t.component,CollisionSource::Brush};
    t.collision.line.normal = {-.8f,0,.6f};
    put(t.p.pawn, "Velocity", Vec3{70,20,-40});
    put(t.p.pawn, "Acceleration", Vec3{100,0,0});
    put_bool(t.p.pawn,"bCollideWorld",true);
    tick_pawn(*f->world,t.p.pawn,.02f);
    tv59_vec(get<Vec3>(t.p.pawn,"Velocity"),{});
    tv59_vec(get<Vec3>(t.p.pawn,"Acceleration"),{});
    tv59_vec(get<Vec3>(t.p.pawn,"Location"),{0,0,200});
    CHECK(t.collision.fits > 0);
}
TEST(w1_tv0059_X04) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    t.collision.switch_on_sweep = PHYS_Swimming;
    put(t.p.pawn,"Velocity",Vec3{60,0,0});
    put(t.p.pawn,"SlideFriction",0.f);
    tick_pawn(*f->world,t.p.pawn,.02f);
    CHECK_EQ(get<uint8_t>(t.p.pawn,"Physics"),PHYS_Swimming);
    CHECK_EQ(t.collision.lines,0);
    tv59_vec(get<Vec3>(t.p.pawn,"Velocity"),{60,0,0});
}
TEST(w1_tv0059_X05) {
    tv59_vec(slide_finish_velocity(PHYS_Slide,false,{70,20,-40},{1,2,-3},.02f),{70,20,-40});
}
TEST(w1_tv0059_X06) {
    tv59_vec(slide_finish_velocity(PHYS_Walking,false,{70,20,-40},{1,2,-3},.02f),{50,100,0});
}
TEST(w1_tv0059_X07) {
    tv59_vec(slide_finish_velocity(PHYS_Walking,true,{70,20,-40},{1,2,-3},.02f),{70,20,0});
}
TEST(w1_tv0059_X08) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    put(t.p.pawn,"Physics",uint8_t(PHYS_Falling));
    put_bool(t.p.pawn,"bForceDesiredRotation",true);
    put_bool(t.p.pawn,"bRollToDesired",true);
    f->vm->goto_state(t.p.pc, names().make("PlayerWalking"), {}, false, false);
    CHECK(tv59_state(t,"PlayerWalking"));
    CHECK_EQ(get<uint8_t>(t.p.pawn,"Physics"),PHYS_Falling);
    CHECK(!get_bool(t.p.pawn,"bForceDesiredRotation") && !get_bool(t.p.pawn,"bRollToDesired"));
}
TEST(w1_tv0059_J01) {
    auto* f = ready();
    if (!f) return;
    Tv59Scene t(*f);
    put_bool(t.p.pc,"bCanJumpWhenSlide",true);
    put_bool(t.p.pc,"bPressedJump",true);
    put_bool(t.p.pawn,"bCanJump",true);
    CHECK(f->world->event(t.p.pc,"ProcessMove"));
    CHECK_EQ(get<uint8_t>(t.p.pawn,"Physics"),PHYS_Slide);
    CHECK_EQ(get<uint8_t>(t.p.pawn,"SpecialMove"),0);
    tv59_vec(get<Vec3>(t.p.pawn,"PendingVelocity"),{});
}

namespace {
void tv59_jump(bool admits) {
    if (skip_if_no_data()) return;
    Fixture f;
    CHECK(f.load());
    if (!f.ok) return;
    Tv59Scene t(f);
    auto* pawn = t.p.pawn;
    auto* special = f.vm->find_function(pawn, names().make("DoSpecialMove"));
    CHECK(special);
    if (!special) return;
    static bool permit;
    static int requests;
    permit = admits;
    requests = 0;
    special->func_flags |= FUNC_Native;
    special->script.clear();
    CHECK(f.vm->register_native(special->path(), [](Vm& vm, Frame& frame, Object* self, uint8_t* result) {
        CHECK_EQ(vm.get_byte(frame),3);
        CHECK(vm.get_bool(frame));
        vm.get_object(frame);
        vm.get_int(frame);
        vm.finish(frame);
        tv59_vec(get<Vec3>(self,"PendingVelocity"), {100,50,839.64278119f});
        tv59_vec(get<Vec3>(self,"Velocity"),{});
        ++requests;
        if (result) amr::put_bool(result,permit);
    }));
    auto* can_jump = f.vm->find_function(pawn, names().make("CanJump"));
    CHECK(can_jump);
    if (!can_jump) return;
    can_jump->func_flags |= FUNC_Native;
    can_jump->script.clear();
    CHECK(f.vm->register_native(can_jump->path(), [](Vm& vm, Frame& frame, Object*, uint8_t* result) {
        vm.finish(frame);
        if (result) amr::put_bool(result,true);
    }));
    auto* volume = f.make("Engine.PhysicsVolume",nullptr,"TV59Gravity");
    put(volume,"ZoneGravity",Vec3{0,0,-750});
    put(pawn,"PhysicsVolume",volume);
    put(f.world->world_info(),"DefaultGravityZ",-750.f);
    put(pawn,"JumpZ",235.f);
    put(pawn,"Velocity",Vec3{100,50,-40});
    put_bool(pawn,"bCanJump",true);
    CHECK(f.world->event(pawn,"DoJump"));
    CHECK_EQ(requests,1);
    CHECK_EQ(get<uint8_t>(pawn,"Physics"),PHYS_Falling);
    if (!admits) {
        tv59_vec(get<Vec3>(pawn,"PendingVelocity"),{});
        tv59_vec(get<Vec3>(pawn,"Velocity"),{100,50,-40});
    }
}
}
TEST(w1_tv0059_J02) { tv59_jump(true); }
TEST(w1_tv0059_J03) { tv59_jump(false); }

namespace {

// TV-0060. The ordered bump and damage cases run the cooked Controller and
// barrier functions. Only the arithmetic sweeps and observation callbacks are
// fixtures; the natural PlayerStart replay uses neither.
struct Tv60Shell : Tv58Level {
    Object* shell = nullptr;
    Object* component = nullptr;
    bool open() {
        if (!load_level("Chapter1_W1_VoT_04_S")) return false;
        shell = at(263);
        component = at(1725);
        CHECK(shell && component);
        if (!shell || !component) return false;
        world->adopt_streamed_level(nullptr, {shell});
        register_anim_natives(*vm, *world);
        register_audio_natives(*vm, *world);
        register_ability_camera_natives(*vm);
        actor_collision_bind(lk);
        return true;
    }
    float threshold() const {
        auto* p = prop(shell, "BreakableSteps");
        auto* field = prop_struct_type(prop_inner(p))->find_prop(names().make("DamageThreshold"));
        float value;
        std::memcpy(&value, static_cast<uint8_t*>(get<ScriptArray>(shell, "BreakableSteps").data) + field->offset,
                    sizeof value);
        return value;
    }
    Object* slide_type() { return lk.find_class("AliceGame.DmgType_SlideBumpDamage"); }
};

// A fresh VM per case owns the injected native callbacks. The original code
// remains in place for everything except the explicitly observed leaf.
using Tv60Hook = void (*)(Vm&, Frame&, Object*, uint8_t*);
void tv60_hook(Tv60Shell& t, const char* path, Tv60Hook observer) {
    auto* fn = static_cast<Function*>(t.lk.find(path, "Function"));
    CHECK(fn);
    if (!fn) return;
    fn->func_flags |= FUNC_Native;
    fn->script.clear();
    CHECK(t.vm->register_native(path, observer));
}

struct Tv60Events {
    std::vector<Object*> bumped;
    std::vector<Object*> other;
    std::vector<Object*> component;
    std::vector<Vec3> normals;
    std::vector<Vec3> center;
    Object* pawn = nullptr;
    Object* wall = nullptr;
    int notify = 0;
    bool consume = false;
    int damage_calls = 0;
    Object* type = nullptr;
    Object* instigator = nullptr;
    int32_t damage = 0;
    Vec3 hit_location{}, momentum{}, falling_velocity{};
    bool omitted_info = false, omitted_causer = false;
    int falling = 0;
    int super_damage = 0;
    int destroyed_events = 0;
    bool delayed_hide = false;
};
Tv60Events* tv60_events = nullptr;
struct Tv60Observe : Tv60Events {
    Tv60Observe() { tv60_events = this; }
    ~Tv60Observe() { tv60_events = nullptr; }
};

void tv60_record_bump(Vm& vm, Frame& f, Object* self, uint8_t*) {
    auto& e = *tv60_events;
    e.bumped.push_back(self);
    e.other.push_back(vm.get_object(f));
    e.component.push_back(vm.get_object(f));
    Vec3 n{};
    vm.get_struct(f, &n, sizeof n);
    vm.finish(f);
    e.normals.push_back(n);
    e.center.push_back(vm.world->get_vec(e.pawn, "Location"));
}

void tv60_record_damage(Vm& vm, Frame& f, Object*, uint8_t*) {
    auto& e = *tv60_events;
    ++e.damage_calls;
    e.damage = vm.get_int(f);
    e.instigator = vm.get_object(f);
    vm.get_struct(f, &e.hit_location, sizeof e.hit_location);
    vm.get_struct(f, &e.momentum, sizeof e.momentum);
    e.type = vm.get_object(f);
    uint8_t hit_info[256]{};
    vm.get_struct(f, hit_info, sizeof hit_info);
    e.omitted_info = !vm.last_parm_given();
    vm.get_object(f);
    e.omitted_causer = !vm.last_parm_given();
    vm.finish(f);
}

struct Tv60Sweep : Tv59Collision {
    bool sweep_cylinder(const Vec3& start, const Vec3& end, float radius, float height, SweepHit* hit,
                        const Vec3* delta, const LineTraceQuery* query) override {
        if (!Tv59Collision::sweep_cylinder(start, end, radius, height, hit, delta, query)) return false;
        return !query || query->accepts(hit->actor, hit->component, hit->source);
    }
};

constexpr Vec3 tv60_start{-166814.4375f, -81348.9765625f, -127237.2421875f};
constexpr Vec3 tv60_delta{21.469f, 21.509f, -5.804f};
constexpr Vec3 tv60_normal{-.2552f, -.1298f, -.9582f};
constexpr Vec3 tv60_commit{-166804.796875f, -81339.3125f, -127239.8515625f};

void tv60_move(int n) {
    Tv60Shell t;
    if (!t.open()) return;
    Tv59Scene scene(t);
    auto& w = *t.world;
    auto* pawn = scene.p.pawn;
    Tv60Observe e;
    e.pawn = pawn;
    auto* pawn_component = get<Object*>(pawn, "CollisionComponent");
    t.shell->cls->probe_mask |= uint64_t{1} << 15;  // Observe the generic actor slot.
    tv60_hook(t, "Engine.Actor.Bump", tv60_record_bump);
    tv60_hook(t, "AliceGame.AlicePawn.Bump", tv60_record_bump);
    tv60_hook(t, "AliceGame.AlicePawn.HitWall", [](Vm& vm, Frame& f, Object*, uint8_t*) {
        Vec3 normal{};
        vm.get_struct(f, &normal, sizeof normal);
        tv60_events->wall = vm.get_object(f);
        vm.get_object(f);
        vm.finish(f);
    });
    CHECK(get_bool(t.shell, "bCollideActors") && get_bool(t.shell, "bBlockActors"));
    put_bool(pawn, "bBlockActors", true);
    put_bool(pawn, "bCollideWorld", true);
    put(pawn, "Location", tv60_start);
    put(pawn, "Velocity", tv60_delta);
    put(pawn, "SlideFriction", 0.f);
    put(scene.p.pc, "WorldInfo", w.world_info());
    Tv60Sweep collision;
    Tv59CollisionScope scope(collision);
    collision.forward = {true, .4493f, {}, tv60_normal, t.shell, t.component, CollisionSource::Synthetic};
    collision.stop_after = 1;
    collision.line = {true, .06f, {}, {0,0,1}, scene.surface, scene.component, CollisionSource::Synthetic};
    put(pawn, "Base", scene.surface);
    constexpr float dt = .025f;
    Vec3 delta = tv60_delta;
    if (n == 2) delta = {21.46875f, 21.5078125f, -5.8046875f};
    if (n == 3) delta = {30,0,0};
    if (n == 2 || n == 3) collision.forward.source = CollisionSource::Convex;
    if (n == 3) collision.forward.time = .01f;
    if (n == 4) put_bool(t.component, "BlockActors", false);
    if (n == 5) put(pawn, "Base", t.shell);
    if (n == 6) put_bool(t.shell, "bWorldGeometry", true);
    if (n == 7) {
        collision.forward.hit = false;
        collision.line = {true, 0.f, {}, {0,0,1}, t.shell, t.component, CollisionSource::Convex};
        put(pawn, "Base", t.shell);
        tv60_hook(t, "AliceGame.GameBreakableActor.TakeDamage", tv60_record_damage);
    }
    if (n == 8 || n == 9) delta = tv59_scale({635,636,-171}, dt);
    if (n == 9) {
        collision.line.hit = false;
        put_bool(pawn, "bCanJump", true);
        put_bool(pawn, "bCanWalkOffLedges", true);
        tv60_hook(t, "Engine.Pawn.Falling", [](Vm& vm, Frame& f, Object* self, uint8_t*) {
            vm.finish(f);
            ++tv60_events->falling;
            tv60_events->falling_velocity = vm.world->get_vec(self, "Velocity");
            // Deliberately choose another mode to exercise the post-callback
            // dispatch, rather than expecting the host to force Falling.
            vm.world->set_byte(self, "Physics", PHYS_None);
        });
    }
    put(pawn, "Velocity", tv59_scale(delta, 1.f / dt));
    put(pawn, "Acceleration", Vec3{});
    tick_pawn(w, pawn, dt);
    if (n <= 3 || n >= 8) {
        CHECK(e.bumped == std::vector<Object*>({t.shell, pawn}));
        CHECK(e.other == std::vector<Object*>({pawn, t.shell}));
        CHECK(e.component == std::vector<Object*>({pawn_component, t.component}));
        CHECK(e.wall == t.shell);
        if (e.center.size() != 2 || e.normals.size() != 2) return;
        tv59_vec(e.normals[0], e.normals[1], 0.f);
        if (n == 1) {
            tv59_vec(e.center[0], tv60_commit, 0.f);
            tv59_vec(e.center[1], tv60_commit, 0.f);
            CHECK(collision.moves.size() >= 2);
            if (collision.moves.size() >= 2) tv59_vec(collision.moves[1].delta, {-2.3564643f,4.6330484f,-3.1962628f});
            tv59_vec(get<Vec3>(pawn, "Location"), {-166807.15625f,-81334.6796875f,-127243.046875f}, .001f);
        }
        if (n == 2) tv59_vec(e.center[1], {-166805.484375f,-81340.0078125f,-127239.6640625f}, 0.f);
        if (n == 3) tv59_vec(e.center[1], tv60_start, 0.f);
        if (n == 8) {
            tv59_vec(get<Vec3>(pawn, "Velocity"), {635,636,-171});
            CHECK_EQ(collision.lines, 1);
            CHECK(pawn_movement_info(pawn).on_floor);
        }
        if (n == 9) {
            CHECK_EQ(e.falling, 1);
            tv59_vec(e.falling_velocity, {635,636,0});
            CHECK_EQ(get<uint8_t>(pawn, "Physics"), PHYS_None);
        }
    } else {
        CHECK(e.bumped.empty());
        if (n == 4) CHECK(e.wall == nullptr);
        if (n == 7) {
            CHECK_EQ(collision.lines, 1);
            CHECK_EQ(e.damage_calls, 0);
        }
    }
    CHECK(w.event_errors().empty());
}

void tv60_controller(int n) {
    Tv60Shell t;
    if (!t.open()) return;
    Tv58Player p(t);
    auto& w = *t.world;
    Tv60Observe e;
    e.pawn = p.pawn;
    e.consume = n == 1;
    tv60_hook(t, "Engine.Controller.NotifyBump", [](Vm& vm, Frame& f, Object*, uint8_t* ret) {
        vm.get_object(f);
        Vec3 normal{};
        vm.get_struct(f, &normal, sizeof normal);
        vm.finish(f);
        ++tv60_events->notify;
        const uint32_t handled = tv60_events->consume;
        std::memcpy(ret, &handled, sizeof handled);
    });
    tv60_hook(t, "AliceGame.GameBreakableActor.TakeDamage", tv60_record_damage);
    p.state(t, "PlayerSlide");
    auto* state = t.vm->current_state_frame(p.pc)->state;
    if (n <= 2) state->probe_mask |= uint64_t{1} << 48;
    if (n == 3) state->ignore_mask &= ~(uint64_t{1} << 48);
    auto* bump = t.vm->find_function(p.pc, names().make("Bump"));
    CHECK(bump == t.lk.find("AliceGame.AlicePlayerController.PlayerSlide.Bump"));
    CHECK_EQ(get<float>(p.pawn, "SlideBumpDamage"), 100.f);
    put(p.pawn, "SlideBumpDamage", 100.75f);
    put(p.pawn, "Location", Vec3{10,20,30});
    put(p.pawn, "Rotation", Rot3{});
    if (n <= 3) {
        const SweepHit hit{true, .5f, {}, {-1,0,0}, t.shell, t.component, CollisionSource::Convex};
        retail_move_notify_blocking_hit(w, p.pawn, hit);
    } else {
        CHECK(w.event_parms(p.pc, "Bump", [&](Function* fn, uint8_t* parms) {
            tv59_set_parm(fn, parms, "Other", n == 4 ? t.shell : nullptr);
            tv59_set_parm(fn, parms, "HitNormal", Vec3{-1,0,0});
        }));
    }
    CHECK_EQ(e.notify, n <= 2 ? 1 : 0);
    CHECK_EQ(e.damage_calls, n == 1 || n == 5 ? 0 : 1);
    if (n == 4) {
        CHECK_EQ(e.damage, 100);
        CHECK(e.instigator == p.pc && e.type == t.slide_type());
        tv59_vec(e.hit_location, {10,20,30}, 0.f);
        tv59_vec(e.momentum, {1,0,0}, 0.f);
        CHECK(e.omitted_info && e.omitted_causer);
    }
    CHECK(w.event_errors().empty());
}

void tv60_damage(int n) {
    Tv60Shell t;
    if (!t.open()) return;
    Tv58RetailProfile profile;
    Tv58Player p(t);
    auto& w = *t.world;
    Tv60Observe e;
    put(t.shell, "APC", p.pc);
    put_bool(p.pawn, "bEnableTargetOnDestroyedActor", n != 2);
    put_bool(t.shell, "bIgnoreEncroachers", true);
    put_bool(t.shell, "bHidden", n == 5);
    CHECK_EQ(t.threshold(), 0.f);
    if (n == 1) {
        const auto* step = prop_struct_type(prop_inner(prop(t.shell, "BreakableSteps")));
        const auto* particles = step->find_prop(names().make("ParticleEmitters"));
        const auto* particle = prop_struct_type(prop_inner(particles));
        const auto* row = static_cast<const uint8_t*>(get<ScriptArray>(t.shell, "BreakableSteps").data);
        const auto emitters = tv59_read<ScriptArray>(step, row, "ParticleEmitters");
        CHECK_EQ(emitters.num, 1);
        if (emitters.num == 1) {
            const auto* emit = static_cast<const uint8_t*>(emitters.data);
            CHECK(tv59_read<Object*>(particle, emit, "Emitter") == t.at(1300));
            const auto offset = tv59_read<Vec3>(particle, emit, "Offset");
            const auto origin = get<Vec3>(t.shell, "Location");
            tv59_vec({origin.x + offset.x, origin.y + offset.y, origin.z + offset.z},
                     {-166705.015625f,-81298.1953125f,-127264.71875f}, 0.f);
        }
    }
    e.delayed_hide = n == 2;
    if (n <= 2) tv60_hook(t, "Engine.Actor.TriggerEventClass", [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        auto& e = *tv60_events;
        auto& w = *vm.world;
        Object* event = vm.get_object(f);
        vm.get_object(f);  // instigator
        for (int i = 0; i < 3; ++i) vm.step(f, f.object, nullptr);
        vm.finish(f);
        if (event != w.linker().find_class("Engine.SeqEvent_Destroyed")) return;
        ++e.destroyed_events;
        CHECK(!get_bool(self, "bCollideActors") && !get_bool(self, "bBlockActors"));
        CHECK(!get_bool(get<Object*>(self, "CollisionComponent"), "BlockRigidBody"));
        CHECK_EQ(get_bool(self, "bDestoryed"), !e.delayed_hide);
        CHECK_EQ(get_bool(self, "bHidden"), !e.delayed_hide);
        CHECK_EQ(e.super_damage, 0);
        if (e.delayed_hide) {
            CHECK_NEAR(w.timer_rate(self, names().make("HideAndDestroy"), self), .1f, .00001f);
            auto* timers = prop(self, "Timers");
            auto* timer = prop_struct_type(prop_inner(timers));
            auto* loop = timer->find_prop(names().make("bLoop"));
            auto* callback = timer->find_prop(names().make("FuncName"));
            const auto& array = get<ScriptArray>(self, "Timers");
            const auto* rows = static_cast<const uint8_t*>(array.data);
            bool seen = false;
            for (int32_t i = 0; i < array.num; ++i) {
                const auto* row = rows + i * prop_element_stride(prop_inner(timers));
                Name name;
                std::memcpy(&name, row + callback->offset, sizeof name);
                if (name != names().make("HideAndDestroy")) continue;
                seen = true;
                CHECK(!bool_get(loop, row + loop->offset));
            }
            CHECK(seen);
        }
    });
    tv60_hook(t, "Engine.KActor.TakeDamage", [](Vm& vm, Frame& f, Object*, uint8_t*) {
        (void)vm.get_int(f);
        (void)vm.get_object(f);
        Vec3 point{};
        vm.get_struct(f, &point, sizeof point);
        vm.get_struct(f, &point, sizeof point);
        vm.get_object(f);
        uint8_t info[256]{};
        vm.get_struct(f, info, sizeof info);
        vm.get_object(f);
        vm.finish(f);
        ++tv60_events->super_damage;
    });
    const auto hit = SweepHit{true,.4493f,tv60_commit,tv60_normal,t.shell,t.component,CollisionSource::Convex};
    const auto old_type = get<uint8_t>(t.shell,"CollisionType");
    auto* cls = n == 3 ? t.lk.find_class("AliceGame.DmgType_VorpalBlade_Melee") : t.slide_type();
    CHECK(cls);
    if (n <= 2) {
        p.state(t, "PlayerSlide");
        put(p.pawn, "Location", tv60_commit);
        retail_move_notify_blocking_hit(w, p.pawn, hit);
    } else {
        CHECK(w.event_parms(t.shell, "TakeDamage", [&](Function* fn, uint8_t* parms) {
            tv59_set_parm(fn, parms, "Damage", n == 4 ? 0 : 100);
            tv59_set_parm(fn, parms, "EventInstigator", p.pc);
            tv59_set_parm(fn, parms, "DamageType", cls);
        }));
    }
    CHECK_EQ(e.super_damage, 1);
    CHECK_EQ(e.destroyed_events, n <= 2 ? 1 : 0);
    CHECK_EQ(t.threshold(), n <= 2 ? -100.f : 0.f);
    CHECK_EQ(get_bool(t.shell,"bCollideActors"), n > 2);
    CHECK_EQ(get_bool(t.shell,"bBlockActors"), n > 2);
    CHECK(get_bool(t.shell,"bCollideWorld") && get_bool(t.shell,"bIgnoreEncroachers"));
    CHECK_EQ(get<uint8_t>(t.shell,"CollisionType"),old_type);
    CHECK(!get_bool(t.shell,"bDeleteMe"));
    CHECK(hit.actor == t.shell && hit.component == t.component);
    CHECK_EQ(get_bool(t.shell,"bHidden"), n == 1 || n == 5);
    CHECK_EQ(get_bool(t.shell,"bDestoryed"), n == 1);
    if (n <= 2) {
        CHECK(!get_bool(t.component,"BlockRigidBody"));
        CHECK_EQ(get<ScriptArray>(t.shell,"FinalPieces").num, 0);
        CHECK_EQ(get_bool(t.shell,"bPendingDestroySelf"), n == 1);
    }
    CHECK_NEAR(w.timer_rate(t.shell, names().make("HideAndDestroy"), t.shell), n == 2 ? .1f : 0.f, .00001f);
    CHECK(w.event_errors().empty());
}

void tv60_registration(bool rigid_body_only) {
    Tv60Shell t;
    if (!t.open()) return;
    Tv58RetailProfile profile;
    auto& w = *t.world;
    auto* pawn = t.make("AliceGame.AlicePawn", nullptr, "TV60RegistrationSource");
    put_bool(pawn,"bBlockActors",true);
    put_bool(t.shell,"bIgnoreEncroachers",true);
    put_bool(t.component,"BlockActors",true);
    CollisionGeometry indexed;
    indexed.add_box({0,0,0},{6,6,6},t.shell,t.component,CollisionSource::Convex);
    indexed.finalize();
    const ActorLineTrace policy{pawn, ActorTraceTargets::Blocking};
    const auto query = policy.geometry_query();
    const auto floor = [&] { return indexed.line_trace({0,0,15},{0,0,-15},{2,2,2},nullptr,-2.f,false,
                                                       SweepContact::Any,nullptr,&query); };
    CHECK(floor().actor == t.shell);
    const uint8_t omit[] = {EX_False,EX_False,EX_EmptyParmValue,EX_EndFunctionParms};
    if (rigid_body_only) {
        CHECK(w.event_parms(t.component,"SetBlockRigidBody",[](Function* fn,uint8_t* parms) {
            if (auto* p = fn->find_prop(names().make("bNewBlockRigidBody"))) bool_set(p,parms+p->offset,false);
        }, {}, true));
        CHECK(!get_bool(t.component,"BlockRigidBody"));
        CHECK(floor().actor == t.shell);
    } else {
        auto* f = t.vm->find_function(t.shell,names().make("SetCollision"));
        const auto old_type = get<uint8_t>(t.shell,"CollisionType");
        Frame frame;
        frame.node = f;
        frame.object = t.shell;
        frame.code = omit;
        frame.code_size = sizeof omit;
        t.vm->native_of(f)(*t.vm,frame,t.shell,nullptr);
        CHECK(!get_bool(t.shell,"bCollideActors") && !get_bool(t.shell,"bBlockActors"));
        CHECK(get_bool(t.shell,"bIgnoreEncroachers") && get_bool(t.shell,"bCollideWorld"));
        CHECK(get_bool(t.component,"CollideActors") && get_bool(t.component,"BlockActors"));
        CHECK(!get_bool(t.shell,"bDeleteMe") && !get_bool(t.shell,"bHidden"));
        CHECK_EQ(get<uint8_t>(t.shell,"CollisionType"),old_type);
        CHECK(!floor().hit);
    }
}

}  // namespace

TEST(w1_tv0060_A01) {
    Tv60Shell t;
    if (!t.open()) return;
    CHECK(get<Object*>(t.shell,"CollisionComponent") == t.component);
    CHECK(get<Object*>(t.component,"StaticMesh") == t.at(1708));
    CHECK(static_mesh_trace_body(t.lk, t.at(1708)) == t.at(1419));
    CHECK_EQ(get<uint8_t>(t.shell,"Physics"), PHYS_None);
    CHECK_EQ(get<ScriptArray>(t.shell,"BreakableSteps").num, 1);
    CHECK_EQ(t.threshold(), 0.f);
    auto types = get<ScriptArray>(t.shell,"DamageTypes");
    CHECK(types.num == 1 && *static_cast<Object**>(types.data) == t.slide_type());
    CHECK_EQ(get<ScriptArray>(t.shell,"FinalPieces").num, 0);
}
TEST(w1_tv0060_M01) { tv60_move(1); }
TEST(w1_tv0060_M02) { tv60_move(2); }
TEST(w1_tv0060_M03) { tv60_move(3); }
TEST(w1_tv0060_M04) { tv60_move(4); }
TEST(w1_tv0060_M05) { tv60_move(5); }
TEST(w1_tv0060_M06) { tv60_move(6); }
TEST(w1_tv0060_M07) { tv60_move(7); }
TEST(w1_tv0060_B01) { tv60_controller(1); }
TEST(w1_tv0060_B02) { tv60_controller(2); }
TEST(w1_tv0060_B03) { tv60_controller(3); }
TEST(w1_tv0060_B04) { tv60_controller(4); }
TEST(w1_tv0060_B05) { tv60_controller(5); }
TEST(w1_tv0060_D01) { tv60_damage(1); }
TEST(w1_tv0060_D02) { tv60_damage(2); }
TEST(w1_tv0060_D03) { tv60_damage(3); }
TEST(w1_tv0060_D04) { tv60_damage(4); }
TEST(w1_tv0060_D05) { tv60_damage(5); }
TEST(w1_tv0060_D06) { tv60_registration(true); }
TEST(w1_tv0060_D07) { tv60_registration(false); }
TEST(w1_tv0060_P01) { tv60_move(8); }
TEST(w1_tv0060_P02) { tv60_move(9); }

namespace {

void falling_contact_case(float clearance, bool wall, bool retail) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "FallingContactPawn");
    auto* cylinder = f->make("Engine.CylinderComponent", pawn, "FallingContactCylinder");
    CHECK(pawn && cylinder);
    if (!pawn || !cylinder) return;
    constexpr float h = 79.f, r = 34.f;
    put(pawn, "CollisionComponent", cylinder);
    put(pawn, "CylinderComponent", cylinder);
    put(cylinder, "CollisionHeight", h);
    put(cylinder, "CollisionRadius", r);

    GeometryCollisionWorld collision;
    collision.geometry.add_box({0, 0, -10}, {400, 400, 10});
    if (wall) collision.geometry.add_box({101, 0, 200}, {1, 200, 200});
    collision.geometry.finalize();
    Tv59CollisionScope collision_scope(collision);
    Tv58RetailProfile profile;
    set_retail_extent(retail);

    // In the wall case the first move hits X=100 before reaching the floor.
    // The projected remainder is still descending and reaches it this tick.
    const float start_x = wall ? 100.f - r * 1.001f - 10.f : 0.f;
    w.set_vec(pawn, "Location", {start_x, 0, h + clearance});
    w.set_vec(pawn, "Velocity", {wall ? 900.f : 180.f, 0, wall ? -850.f : -300.f});
    w.set_byte(pawn, "Physics", PHYS_Falling);
    const auto landings = pawn_movement_info(pawn).landings;
    constexpr float dt = 1.f / 30.f;
    tick_pawn(w, pawn, dt);
    if (retail && !wall) {
        const auto first = w.get_vec(pawn, "Location");
        CHECK_EQ(w.get_byte(pawn, "Physics"), PHYS_Falling);
        CHECK(!pawn_movement_info(pawn).on_floor);
        CHECK_EQ(pawn_movement_info(pawn).landings, landings);
        CHECK_NEAR(first.z, h + clearance + w.get_vec(pawn, "Velocity").z * dt, 0.01f);
        CHECK(first.z > h + 30.f);
        for (int i = 0; i < 16 && w.get_byte(pawn, "Physics") == PHYS_Falling; ++i) {
            const float previous_z = w.get_vec(pawn, "Location").z;
            const float previous_speed = w.get_vec(pawn, "Velocity").z;
            tick_pawn(w, pawn, dt);
            const float z = w.get_vec(pawn, "Location").z;
            CHECK(previous_z - z <= (-previous_speed + 34.f) * dt + 0.01f);
        }
    }

    const auto& info = pawn_movement_info(pawn);
    CHECK_EQ(w.get_byte(pawn, "Physics"), PHYS_Walking);
    CHECK_EQ(info.landings, landings + 1);
    CHECK_EQ(info.wall_hits, wall ? 1 : 0);
    CHECK(info.on_floor);
    CHECK_NEAR(info.floor_normal.z, 1.f, 0.001f);
    CHECK_NEAR(w.get_vec(pawn, "Location").z, h, 0.01f);
    CHECK_EQ(w.get_vec(pawn, "Velocity").z, 0.f);
    if (wall) {
        CHECK_NEAR(info.last_wall_normal.x, -1.f, 0.001f);
        CHECK_NEAR(w.get_vec(pawn, "Location").x, start_x + 10.f, 0.01f);
    }
    forget_pawn_movement(pawn);
    w.destroy(pawn);
}

}  // namespace

TEST(w1_retail_falling_lands_only_on_direct_contact) {
    for (float clearance : {50.f, 80.f, 110.f})
        falling_contact_case(clearance, false, true);
}

TEST(w1_retail_falling_lands_after_wall_deflection) {
    falling_contact_case(14.f, true, true);
}

TEST(w1_legacy_falling_retains_floor_probe) {
    falling_contact_case(110.f, false, false);
}
