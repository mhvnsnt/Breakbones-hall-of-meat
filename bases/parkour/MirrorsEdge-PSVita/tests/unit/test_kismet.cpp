// Kismet unit tests: hand-built sequences over the real Engine classes (so
// the property layout, link structs and VM calls are the game's), plus a real
// level integration case that runs the two level-loaded events.
//
// Cases using retail packages skip when they are unavailable.
#include <random>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/kismet.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/natives_gfx.h"
#include "core/player.h"
#include "core/package.h"
#include "core/props.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"
#include "suite_fixture.h"
#include "test_package_dir.h"

using namespace amr;

namespace {

const char* kDataDir = amrtest::package_data_dir();

bool data_available() {
    std::FILE* f = std::fopen((std::string(kDataDir) + "/Engine.upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool skip_if_no_data() {
    if (data_available()) return false;
    amrtest::skip("%s is not present", kDataDir);
    return true;
}

bool load_and_link(const std::vector<std::string>& names, Linker* lk, InstanceStats* inst) {
    for (const std::string& n : names) {
        std::string err;
        auto p = Package::load_file(std::string(kDataDir) + "/" + n + ".upk", &err);
        if (!p) return false;
        lk->add_package(std::move(p));
    }
    lk->link();
    instantiate_all(*lk, inst);
    return true;
}

// ---------------------------------------------------------------------------
// Synthetic sequence builder over the real Engine classes
// ---------------------------------------------------------------------------
struct Builder {
    Linker& lk;
    Vm& vm;
    World& world;

    Object* make(const char* cls, Object* outer, const char* name) {
        Class* c = lk.find_class(cls);
        if (!c) return nullptr;
        return vm.new_object(c, outer, names().make(name));
    }

    static Property* prop(Object* o, const char* n) {
        return o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
    }
    static ScriptArray* array(Object* o, const char* n) {
        Property* p = prop(o, n);
        return p && p->pk == PropKind::Array ? reinterpret_cast<ScriptArray*>(o->props + p->offset)
                                             : nullptr;
    }
    static uint8_t* grow(Object* o, const char* n, int count) {
        Property* p = prop(o, n);
        if (!p || p->pk != PropKind::Array) return nullptr;
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
        array_resize(*a, count, es);
        return static_cast<uint8_t*>(a->data);
    }
    static void add_object(Object* o, const char* n, Object* v) {
        auto* a = array(o, n);
        if (!a) return;
        Property* p = prop(o, n);
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        const int32_t at = a->num;
        array_resize(*a, at + 1, es);
        std::memcpy(static_cast<uint8_t*>(a->data) + size_t(at) * size_t(es), &v, sizeof v);
    }
    static void set_bool(Object* o, const char* n, bool v) {
        Property* p = prop(o, n);
        if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
    }
    static void set_int(Object* o, const char* n, int32_t v) {
        Property* p = prop(o, n);
        if (p && p->pk == PropKind::Int) std::memcpy(o->props + p->offset, &v, 4);
    }
    static void set_float(Object* o, const char* n, float v) {
        Property* p = prop(o, n);
        if (p && p->pk == PropKind::Float) std::memcpy(o->props + p->offset, &v, 4);
    }
    static void set_object(Object* o, const char* n, Object* v) {
        Property* p = prop(o, n);
        if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
            std::memcpy(o->props + p->offset, &v, sizeof v);
    }
    static void set_int_array(Object* o, const char* n, const std::vector<int>& values) {
        Property* p = prop(o, n);
        if (!p || p->pk != PropKind::Array) return;
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
        array_resize(*a, int32_t(values.size()), es);
        for (size_t i = 0; i < values.size(); ++i)
            std::memcpy(static_cast<uint8_t*>(a->data) + i * size_t(es), &values[i], 4);
    }
    static void set_location(Object* o, float x, float y, float z) {
        Property* p = prop(o, "Location");
        if (!p || p->pk != PropKind::Struct) return;
        float v[3] = {x, y, z};
        std::memcpy(o->props + p->offset, v, sizeof v);
    }
    static void set_yaw(Object* o, int16_t yaw) {
        Property* p = prop(o, "Rotation");
        if (!p || p->pk != PropKind::Struct) return;
        int32_t rot[3] = {0, yaw, 0};
        std::memcpy(o->props + p->offset, rot, sizeof rot);
    }

    static void set_name(Object* o, const char* n, const char* v) {
        Property* p = prop(o, n);
        if (p && p->pk == PropKind::Name) {
            Name name = names().make(v);
            std::memcpy(o->props + p->offset, &name, sizeof name);
        }
    }

    struct LinkRef {
        Object* op = nullptr;
        int input = 0;
    };

    static void output(Object* op, int index, const char* desc, const std::vector<LinkRef>& targets,
                       bool disabled = false, float delay = 0.f) {
        Property* p = prop(op, "OutputLinks");
        if (!p) return;
        Property* inner = prop_inner(p);
        Struct* s = prop_struct_type(inner);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        if (index >= arr->num) array_resize(*arr, index + 1, es);
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
        Property* dp = s ? s->find_prop(names().make("LinkDesc")) : nullptr;
        if (dp) str_set(*reinterpret_cast<ScriptArray*>(e + dp->offset), desc);
        Property* dis = s ? s->find_prop(names().make("bDisabled")) : nullptr;
        if (dis) bool_set(dis, e + dis->offset, disabled);
        Property* delay_prop = s ? s->find_prop(names().make("ActivateDelay")) : nullptr;
        if (delay_prop) std::memcpy(e + delay_prop->offset, &delay, sizeof delay);
        Property* lp = s ? s->find_prop(names().make("Links")) : nullptr;
        if (!lp || targets.empty()) return;
        Property* li = prop_inner(lp);
        Struct* ls = prop_struct_type(li);
        const int32_t les = li ? prop_element_stride(li) : 0;
        auto* links = reinterpret_cast<ScriptArray*>(e + lp->offset);
        array_resize(*links, int32_t(targets.size()), les);
        for (size_t k = 0; k < targets.size(); ++k) {
            uint8_t* le = static_cast<uint8_t*>(links->data) + k * size_t(les);
            Property* op_p = ls ? ls->find_prop(names().make("LinkedOp")) : nullptr;
            Property* idx_p = ls ? ls->find_prop(names().make("InputLinkIdx")) : nullptr;
            if (op_p) std::memcpy(le + op_p->offset, &targets[k].op, sizeof(Object*));
            if (idx_p) std::memcpy(le + idx_p->offset, &targets[k].input, 4);
        }
    }

    static void input(Object* op, int index, const char* desc, Object* entry = nullptr,
                      float delay = 0.f, bool disabled = false) {
        Property* p = prop(op, "InputLinks");
        if (!p) return;
        Property* inner = prop_inner(p);
        Struct* s = prop_struct_type(inner);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        if (index >= arr->num) array_resize(*arr, index + 1, es);
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
        Property* dp = s ? s->find_prop(names().make("LinkDesc")) : nullptr;
        if (dp) str_set(*reinterpret_cast<ScriptArray*>(e + dp->offset), desc);
        Property* linked = s ? s->find_prop(names().make("LinkedOp")) : nullptr;
        if (linked) std::memcpy(e + linked->offset, &entry, sizeof entry);
        Property* delay_prop = s ? s->find_prop(names().make("ActivateDelay")) : nullptr;
        if (delay_prop) std::memcpy(e + delay_prop->offset, &delay, sizeof delay);
        Property* dis = s ? s->find_prop(names().make("bDisabled")) : nullptr;
        if (dis) bool_set(dis, e + dis->offset, disabled);
    }

    static void variable(Object* op, int index, const char* desc, Class* type,
                         const std::vector<Object*>& vars, bool writeable,
                         const char* property_name = "") {
        Property* p = prop(op, "VariableLinks");
        if (!p) return;
        Property* inner = prop_inner(p);
        Struct* s = prop_struct_type(inner);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        if (index >= arr->num) array_resize(*arr, index + 1, es);
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
        Property* dp = s ? s->find_prop(names().make("LinkDesc")) : nullptr;
        if (dp) str_set(*reinterpret_cast<ScriptArray*>(e + dp->offset), desc);
        Property* tp = s ? s->find_prop(names().make("ExpectedType")) : nullptr;
        if (tp) std::memcpy(e + tp->offset, &type, sizeof(Object*));
        Property* wp = s ? s->find_prop(names().make("bWriteable")) : nullptr;
        if (wp) bool_set(wp, e + wp->offset, writeable);
        Property* pp = s ? s->find_prop(names().make("PropertyName")) : nullptr;
        if (pp && *property_name) {
            Name n = names().make(property_name);
            std::memcpy(e + pp->offset, &n, sizeof n);
        }
        Property* lp = s ? s->find_prop(names().make("LinkedVariables")) : nullptr;
        if (!lp) return;
        Property* li = prop_inner(lp);
        const int32_t les = li ? prop_element_stride(li) : 0;
        auto* links = reinterpret_cast<ScriptArray*>(e + lp->offset);
        array_resize(*links, int32_t(vars.size()), les);
        for (size_t k = 0; k < vars.size(); ++k)
            std::memcpy(static_cast<uint8_t*>(links->data) + k * size_t(les), &vars[k], sizeof(Object*));
    }

    static bool get_bool(Object* o, const char* n) {
        Property* p = prop(o, n);
        return p && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
    }
    static int32_t get_int(Object* o, const char* n) {
        Property* p = prop(o, n);
        int32_t v = 0;
        if (p && p->pk == PropKind::Int) std::memcpy(&v, o->props + p->offset, 4);
        return v;
    }
    static float get_float(Object* o, const char* n) {
        Property* p = prop(o, n);
        float v = 0;
        if (p && p->pk == PropKind::Float) std::memcpy(&v, o->props + p->offset, 4);
        return v;
    }
};

struct Fixture {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    std::unique_ptr<Kismet> kismet;
    bool ok = false;

    bool load() {
        if (!data_available()) return false;
        if (!load_and_link({"Core", "Engine"}, &lk, &inst)) return false;
        vm = std::make_unique<Vm>(lk);
        vm->register_core_natives();
        world = std::make_unique<World>(lk, *vm);
        world->register_natives();
        kismet = std::make_unique<Kismet>(lk, *vm, *world);
        kismet->register_natives();
        ok = true;
        return true;
    }

    Builder builder() { return Builder{lk, *vm, *world}; }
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

// ---------------------------------------------------------------------------
// Cases
// ---------------------------------------------------------------------------
TEST(me_music_bank_incremental_reuse_before_crossfade) {
    Property tracks, name;
    tracks.name = names().make("MusicTrackBank");
    tracks.pk = PropKind::Array;
    name.name = names().make("VarName");
    name.pk = PropKind::Name;
    name.offset = 0;
    Class bank, unrelated;
    bank.own_props = {&tracks, &name};
    Name value = names().make("Score");
    Object a, b, other;
    a.cls = b.cls = &bank;
    a.props = b.props = reinterpret_cast<uint8_t*>(&value);
    other.cls = &unrelated;
    std::vector<Object*> objects(8192, &other);
    objects.back() = &b;
    MusicBankIndex index;
    FreedSlots freed;
    index.prepare(objects, 1, freed);
    objects.insert(objects.end(), 4096, &other);
    const auto start = index.inspected();
    for (unsigned id = 1; id < 4096; ++id) {
        objects[id] = nullptr;
        freed.slots.push_back(id);
    }
    index.prepare(objects, 2, freed, 512);
    CHECK(index.inspected() - start <= 512);
    objects[7] = &a;
    objects[3000] = &a;
    index.prepare(objects, 3, freed, 512);
    objects[7] = &other;
    freed.slots.push_back(7);
    for (int tick = 0; tick < 36; ++tick) {
        const auto before = index.inspected();
        index.prepare(objects, 4, freed, 512);
        CHECK(index.inspected() - before <= 512);
    }
    const auto prepared = index.inspected();
    CHECK(index.find(objects, 4, freed, value) == &a);
    CHECK_EQ(index.inspected(), prepared);
    objects[3000] = nullptr;
    freed.slots.push_back(3000);
    index.prepare(objects, 5, freed, 1);
    CHECK(index.find(objects, 5, freed, value) == &b);
}

TEST(kismet_music_bank_slot_order_and_live_names) {
    Property tracks, name;
    tracks.name = names().make("MusicTrackBank");
    tracks.pk = PropKind::Array;
    name.name = names().make("VarName");
    name.pk = PropKind::Name;
    name.offset = 0;
    Class bank, unrelated;
    bank.own_props = {&tracks, &name};
    unrelated.own_props = {&name};
    Object first, second, other;
    const Name wanted = names().make("TestBank");
    Name a = wanted, b = wanted;
    first.cls = second.cls = &bank;
    other.cls = &unrelated;
    first.props = reinterpret_cast<uint8_t*>(&a);
    other.props = second.props = reinterpret_cast<uint8_t*>(&b);
    std::vector<Object*> objects{nullptr, &other, &first, &second};
    MusicBankIndex index;
    FreedSlots freed;
    CHECK(index.find(objects, 1, freed, wanted) == &first);
    a = {};
    CHECK(index.find(objects, 1, freed, wanted) == &second);
    objects[1] = objects[3] = nullptr;
    freed.slots = {1, 3};
    CHECK(!index.find(objects, 2, freed, wanted));
    objects[1] = &second;
    CHECK(index.find(objects, 3, freed, wanted) == &second);
    a = wanted;
    CHECK(index.find(objects, 3, freed, wanted) == &second);
    a = {};
    objects[1] = nullptr;
    freed.slots.push_back(1);
    objects.push_back(&second);
    CHECK(index.find(objects, 4, freed, wanted) == &second);
    // A departure costs what it frees, not a look at all that stays.
    objects.insert(objects.end(), 1000, &other);
    CHECK(index.find(objects, 5, freed, wanted) == &second);
    const auto before = index.inspected();
    objects[500] = nullptr;
    objects[4] = nullptr;
    freed.slots.insert(freed.slots.end(), {4, 500});
    CHECK(!index.find(objects, 6, freed, wanted));
    objects[500] = &second;
    CHECK(index.find(objects, 7, freed, wanted) == &second);
    CHECK_EQ(index.inspected() - before, 1u);
}

TEST(kismet_checkpoint_pending_input_waits_for_saved_delay_and_level) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "SavedAudioSequence");
    Object* action = b.make("Engine.SeqAct_SetBool", seq, "SavedAction");
    Object* value = b.make("Engine.SeqVar_Bool", seq, "SavedValue");
    Builder::add_object(seq, "SequenceObjects", action);
    Builder::add_object(seq, "SequenceObjects", value);
    Builder::set_bool(action, "DefaultValue", true);
    Builder::input(action, 0, "In");
    Builder::variable(action, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {value}, true);
    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    // Initialize independently: destination sequence arrives later.
    Object* root = b.make("Engine.Sequence", nullptr, "SavedRoot");
    CHECK(k.adopt_sequence(root, &err));
    k.restore_delayed_activation(action->path(), 0, .125f);
    k.tick(.0625f);
    CHECK_EQ(Builder::get_int(action, "ActivateCount"),0);
    CHECK(k.adopt_sequence(seq, &err));
    k.tick(.0625f);
    CHECK_EQ(Builder::get_int(action, "ActivateCount"),1);
    CHECK(Builder::get_int(value, "bValue") != 0);
    k.tick(1.f);
    CHECK_EQ(Builder::get_int(action, "ActivateCount"),1);
}

TEST(kismet_event_reaches_action_and_writes_variable) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "TestSequence");
    Object* event = b.make("Engine.SeqEvent_RemoteEvent", seq, "Event");
    Object* action = b.make("Engine.SeqAct_SetBool", seq, "SetBool");
    Object* value = b.make("Engine.SeqVar_Bool", seq, "BoolVar");
    CHECK(seq && event && action && value);
    if (!seq || !event || !action || !value) return;

    Builder::add_object(seq, "SequenceObjects", event);
    Builder::add_object(seq, "SequenceObjects", action);
    Builder::add_object(seq, "SequenceObjects", value);
    Builder::set_name(event, "EventName", "TestEvent");
    Builder::set_bool(action, "DefaultValue", true);
    Builder::input(action, 0, "In");
    Builder::output(event, 0, "Out", {{action, 0}});
    Builder::variable(action, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {value}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    CHECK(k.adopt_sequence(seq, &err));
    CHECK(k.activate_event(event, nullptr, nullptr));
    CHECK_EQ(int(k.event_activations()), 1);
    CHECK(Builder::get_int(value, "bValue") == 0);
    k.tick(1.f / 30.f);
    CHECK_EQ(int(k.activations()), 1);
    CHECK(Builder::get_int(value, "bValue") != 0);
    CHECK(Builder::get_int(action, "ActivateCount") == 1);
    // A second event keeps the variable set and counts again.
    CHECK(k.activate_event(event, nullptr, nullptr));
    k.tick(1.f / 30.f);
    CHECK_EQ(int(k.activations()), 2);
}

TEST(kismet_latent_delay_fires_finished_then_links) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "DelaySequence");
    Object* event = b.make("Engine.SeqEvent_RemoteEvent", seq, "Event");
    Object* delay = b.make("Engine.SeqAct_Delay", seq, "Delay");
    Object* action = b.make("Engine.SeqAct_SetBool", seq, "After");
    Object* value = b.make("Engine.SeqVar_Bool", seq, "BoolVar");
    CHECK(seq && event && delay && action && value);
    if (!seq || !event || !delay || !action || !value) return;

    Builder::add_object(seq, "SequenceObjects", event);
    Builder::add_object(seq, "SequenceObjects", delay);
    Builder::add_object(seq, "SequenceObjects", action);
    Builder::add_object(seq, "SequenceObjects", value);
    Builder::set_name(event, "EventName", "DelayEvent");
    Builder::set_float(delay, "Duration", 0.1f);
    Builder::input(delay, 0, "Start");
    Builder::output(event, 0, "Out", {{delay, 0}});
    Builder::output(delay, 0, "Finished", {{action, 0}});
    Builder::input(action, 0, "In");
    Builder::set_bool(action, "DefaultValue", true);
    Builder::variable(action, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {value}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    CHECK(k.adopt_sequence(seq, &err));
    CHECK(k.activate_event(event, nullptr, nullptr));
    k.tick(0.033f);  // activates the delay
    CHECK(Builder::get_int(value, "bValue") == 0);
    k.tick(0.06f);   // 0.06 left
    CHECK(Builder::get_int(value, "bValue") == 0);
    k.tick(0.06f);   // delay finishes, Finished impulse set
    CHECK(Builder::get_int(value, "bValue") == 0);
    k.tick(0.033f);  // Finished reaches the action
    CHECK(Builder::get_int(value, "bValue") != 0);
}

// The bound property pointers must not freeze values: a script write between
// two ticks has to be seen by the next update.
TEST(kismet_bound_fields_read_values_changed_between_ticks) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "MutateSequence");
    Object* event = b.make("Engine.SeqEvent_RemoteEvent", seq, "Event");
    Object* delay = b.make("Engine.SeqAct_Delay", seq, "Delay");
    Object* action = b.make("Engine.SeqAct_SetBool", seq, "After");
    Object* value = b.make("Engine.SeqVar_Bool", seq, "BoolVar");
    CHECK(seq && event && delay && action && value);
    if (!seq || !event || !delay || !action || !value) return;

    Builder::add_object(seq, "SequenceObjects", event);
    Builder::add_object(seq, "SequenceObjects", delay);
    Builder::add_object(seq, "SequenceObjects", action);
    Builder::add_object(seq, "SequenceObjects", value);
    Builder::set_name(event, "EventName", "MutateEvent");
    Builder::set_float(delay, "Duration", 5.f);
    Builder::input(delay, 0, "Start");
    Builder::output(event, 0, "Out", {{delay, 0}});
    Builder::output(delay, 0, "Finished", {{action, 0}});
    Builder::input(action, 0, "In");
    Builder::set_bool(action, "DefaultValue", true);
    Builder::variable(action, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {value}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    CHECK(k.adopt_sequence(seq, &err));
    CHECK(k.activate_event(event, nullptr, nullptr));
    k.tick(0.033f);  // the event impulse activates the delay
    k.tick(0.1f);    // first delay update: RemainingTime 5 -> 4.9
    const float left = Builder::get_float(delay, "RemainingTime");
    CHECK(left > 4.f && left < 5.f);
    CHECK(Builder::get_int(value, "bValue") == 0);
    // Script-equivalent write to the bound countdown between two ticks.
    Builder::set_float(delay, "RemainingTime", 0.05f);
    k.tick(0.1f);  // read live: the delay finishes now and queues Finished
    CHECK(Builder::get_int(value, "bValue") == 0);
    k.tick(0.033f);  // Finished reaches the action
    CHECK(Builder::get_int(value, "bValue") != 0);
    // The action's bound DefaultValue is read when it is activated, not cached
    // at bind time: the same output with a false value writes false.
    Builder::set_int(value, "bValue", 0);
    Builder::set_bool(action, "DefaultValue", false);
    CHECK(k.activate_output_link(delay, 0));
    k.tick(0.033f);
    CHECK(Builder::get_int(value, "bValue") == 0);
    Builder::set_bool(action, "DefaultValue", true);
    CHECK(k.activate_output_link(delay, 0));
    k.tick(0.033f);
    CHECK(Builder::get_int(value, "bValue") != 0);
}

TEST(kismet_disabled_output_does_not_activate) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "DisabledSequence");
    Object* event = b.make("Engine.SeqEvent_RemoteEvent", seq, "Event");
    Object* action = b.make("Engine.SeqAct_SetBool", seq, "SetBool");
    CHECK(seq && event && action);
    if (!seq || !event || !action) return;
    Builder::add_object(seq, "SequenceObjects", event);
    Builder::add_object(seq, "SequenceObjects", action);
    Builder::set_name(event, "EventName", "DisabledEvent");
    Builder::input(action, 0, "In");
    Builder::output(event, 0, "Out", {{action, 0}}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    CHECK(k.adopt_sequence(seq, &err));
    CHECK(k.activate_event(event, nullptr, nullptr));
    k.tick(1.f / 30.f);
    CHECK_EQ(int(k.activations()), 0);
    CHECK_EQ(int(k.event_activations()), 1);
}

TEST(kismet_setbool_from_named_variable) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "NamedSequence");
    Object* event = b.make("Engine.SeqEvent_RemoteEvent", seq, "Event");
    Object* action = b.make("Engine.SeqAct_SetBool", seq, "SetBool");
    Object* named = b.make("Engine.SeqVar_Named", seq, "Named");
    Object* target = b.make("Engine.SeqVar_Bool", seq, "TargetVar");
    Object* source = b.make("Engine.SeqVar_Bool", seq, "SourceVar");
    CHECK(seq && event && action && named && target && source);
    if (!seq || !event || !action || !named || !target || !source) return;

    Builder::add_object(seq, "SequenceObjects", event);
    Builder::add_object(seq, "SequenceObjects", action);
    Builder::add_object(seq, "SequenceObjects", named);
    Builder::add_object(seq, "SequenceObjects", target);
    Builder::add_object(seq, "SequenceObjects", source);
    Builder::set_name(event, "EventName", "NamedEvent");
    Builder::set_name(source, "VarName", "GlobalBool");
    Builder::set_name(named, "FindVarName", "GlobalBool");
    Builder::set_bool(action, "DefaultValue", true);
    Builder::input(action, 0, "In");
    Builder::output(event, 0, "Out", {{action, 0}});
    Builder::variable(action, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {named}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    CHECK(k.adopt_sequence(seq, &err));
    CHECK(k.activate_event(event, nullptr, nullptr));
    k.tick(1.f / 30.f);
    CHECK(Builder::get_int(source, "bValue") != 0);
    CHECK(Builder::get_int(target, "bValue") == 0);
}

TEST(kismet_registration_ends_with_the_world) {
    Linker linker;
    Vm vm(linker);
    {
        World world(linker, vm);
        CHECK(world.kismet() == nullptr);
        register_kismet_natives(vm, world);
        CHECK(world.kismet() != nullptr);
    }
    // The instance goes with its world, and the Vm no longer points at it, so
    // a later Kismet native finds no world instead of a destroyed one.
    CHECK(vm.world == nullptr);
}

TEST(kismet_hooks_without_an_instance_are_no_ops) {
    Linker linker;
    Vm vm(linker);
    World world(linker, vm);
    CHECK(world.kismet() == nullptr);
    // A world that never registered the natives (the host tools that only
    // measure script) must answer every hook with nothing, not with a stale one.
    kismet_tick(world, 1.f / 30.f);
    kismet_level_start(world);
    kismet_print_summary(world);
    CHECK(kismet_matinee_report(world).empty());
    CHECK(vm.world == &world);
}

// Two live worlds, each with its own instance: the shape an async reload and the
// level-unload cases below need. The worlds share one linker (as a reload does)
// but each has its own Vm and its own hand-built sequence.
struct TwoKismetWorlds {
    Linker lk;
    InstanceStats inst;
    // The Vms are declared before the worlds so they outlive them: World's
    // destructor reaches back into its Vm.
    std::unique_ptr<Vm> vm_a, vm_b;
    std::unique_ptr<World> a, b;

    bool load() {
        if (!data_available()) return false;
        if (!load_and_link({"Core", "Engine"}, &lk, &inst)) return false;
        vm_a = std::make_unique<Vm>(lk);
        vm_a->register_core_natives();
        vm_b = std::make_unique<Vm>(lk);
        vm_b->register_core_natives();
        a = std::make_unique<World>(lk, *vm_a);
        a->register_natives();
        b = std::make_unique<World>(lk, *vm_b);
        b->register_natives();
        register_kismet_natives(*vm_a, *a);
        register_kismet_natives(*vm_b, *b);
        return a->kismet() && b->kismet();
    }
};

// One root sequence whose single RemoteEvent drives a SetBool, so a tick shows
// whether a particular instance is still live.
struct OneEventSequence {
    Object* root = nullptr;
    Object* event = nullptr;
    Object* action = nullptr;
};

OneEventSequence build_one_event(Linker& lk, Vm& vm, World& world, const char* seq_name,
                                 const char* event_name) {
    Builder b{lk, vm, world};
    OneEventSequence s;
    s.root = b.make("Engine.Sequence", nullptr, seq_name);
    s.event = b.make("Engine.SeqEvent_RemoteEvent", s.root, "Event");
    s.action = b.make("Engine.SeqAct_SetBool", s.root, "SetBool");
    if (!s.root || !s.event || !s.action) return OneEventSequence{};
    Builder::add_object(s.root, "SequenceObjects", s.event);
    Builder::add_object(s.root, "SequenceObjects", s.action);
    Builder::set_name(s.event, "EventName", event_name);
    Builder::set_bool(s.action, "DefaultValue", true);
    Builder::input(s.action, 0, "In");
    Builder::output(s.event, 0, "Out", {{s.action, 0}});
    return s;
}

TEST(kismet_unloading_one_world_leaves_the_other_intact) {
    if (skip_if_no_data()) return;
    TwoKismetWorlds w;
    const bool loaded = w.load();
    CHECK(loaded);
    if (!loaded) return;
    const OneEventSequence a = build_one_event(w.lk, *w.vm_a, *w.a, "RootA", "EventA");
    const OneEventSequence b = build_one_event(w.lk, *w.vm_b, *w.b, "RootB", "EventB");
    CHECK(a.root && b.root);
    if (!a.root || !b.root) return;
    std::string err;
    CHECK(w.a->kismet()->adopt_sequence(a.root, &err));
    CHECK(w.b->kismet()->adopt_sequence(b.root, &err));
    CHECK_EQ(int(w.a->kismet()->sequences().size()), 1);
    CHECK_EQ(int(w.b->kismet()->sequences().size()), 1);
    CHECK_EQ(int(w.a->kismet()->events().size()), 1);
    CHECK_EQ(int(w.b->kismet()->events().size()), 1);

    // Unloading a level prunes the instance that owns those objects and no
    // other: the second world keeps its sequence and its event.
    w.a->kismet()->remove_level({a.root, a.event, a.action});
    CHECK_EQ(int(w.a->kismet()->sequences().size()), 0);
    CHECK_EQ(int(w.a->kismet()->events().size()), 0);
    CHECK_EQ(int(w.b->kismet()->sequences().size()), 1);
    CHECK_EQ(int(w.b->kismet()->events().size()), 1);

    // The surviving world still runs its own event, and ticking the pruned one
    // changes nothing there.
    CHECK(w.b->kismet()->activate_event(b.event, nullptr, nullptr));
    kismet_tick(*w.b, 1.f / 30.f);
    CHECK_EQ(int(w.b->kismet()->event_activations()), 1);
    CHECK_EQ(int(w.b->kismet()->activations()), 1);
    kismet_tick(*w.a, 1.f / 30.f);
    CHECK_EQ(int(w.b->kismet()->event_activations()), 1);
    CHECK_EQ(int(w.b->kismet()->activations()), 1);
    CHECK_EQ(int(w.a->kismet()->event_activations()), 0);
    CHECK_EQ(int(w.a->kismet()->activations()), 0);
}

TEST(kismet_destroying_one_world_leaves_the_other_ticking) {
    if (skip_if_no_data()) return;
    TwoKismetWorlds w;
    const bool loaded = w.load();
    CHECK(loaded);
    if (!loaded) return;
    const OneEventSequence a = build_one_event(w.lk, *w.vm_a, *w.a, "RootA", "EventA");
    const OneEventSequence b = build_one_event(w.lk, *w.vm_b, *w.b, "RootB", "EventB");
    CHECK(a.root && b.root);
    if (!a.root || !b.root) return;
    std::string err;
    CHECK(w.a->kismet()->adopt_sequence(a.root, &err));
    CHECK(w.b->kismet()->adopt_sequence(b.root, &err));
    Kismet* const kb = w.b->kismet();

    w.a.reset();  // the whole world, its Kismet and its Vm registration
    // Destroying a world unhooks its Vm, so a Kismet native still reaching for
    // it finds no world (it fails) instead of a freed instance.
    CHECK(w.vm_a->world == nullptr);
    CHECK(w.b->kismet() == kb);

    CHECK(kb->activate_event(b.event, nullptr, nullptr));
    for (int i = 0; i < 3; ++i) kismet_tick(*w.b, 1.f / 30.f);
    CHECK_EQ(int(kb->event_activations()), 1);
    CHECK_EQ(int(kb->activations()), 1);
}

TEST(kismet_level_loaded_events_reach_the_first_ops) {
    if (skip_if_no_data()) return;
    Linker lk;
    InstanceStats inst;
    const std::vector<std::string> packages = {"Core",     "Engine", "GameFramework", "IpDrv", "GFxUI",
                                               "Kynapse",  "AliceGame", "Chapter1_L1_P",
                                               "Chapter1_L1_Doctor_Ins"};
    if (!load_and_link(packages, &lk, &inst)) {
        amrtest::skip("the nine packages did not link");
        return;
    }
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    std::string err;
    if (!world.adopt_levels({"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"}, &err)) {
        amrtest::skip("%s", err.c_str());
        return;
    }
    register_engine_actor_natives(vm, world);
    register_kismet_natives(vm, world);
    Object* wi = world.world_info();
    Function* get = lk.find_function(wi->cls, names().make("GetGameSequence"));
    CHECK(get && vm.native_of(get));
    if (!get || !vm.native_of(get)) return;
    auto game_sequence = [&]() {
        Frame frame;
        frame.node = get;
        frame.object = wi;
        frame.parm_buffer = true;
        Object* sequence = nullptr;
        vm.native_of(get)(vm, frame, wi, reinterpret_cast<uint8_t*>(&sequence));
        return sequence;
    };
    CHECK(game_sequence() == nullptr);
    CHECK(world.kismet()->initialize({"Chapter1_L1_Doctor_Ins"}, &err));
    CHECK(game_sequence() == nullptr);
    register_kismet_natives(vm, world, true);
    Kismet& levels = *world.kismet();
    CHECK(levels.initialize({"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"}, &err));
    Object* expected = lk.find("Chapter1_L1_P.TheWorld.PersistentLevel.Main_Sequence", "Sequence");
    CHECK(expected && game_sequence() == expected);
    CHECK_EQ(int(levels.sequences().size()), 5);
    CHECK_EQ(int(levels.events().size()), 15);
    levels.level_start();
    CHECK_EQ(int(levels.event_activations()), 2);
    for (int i = 0; i < 4; ++i) levels.tick(1.f / 30.f);
    CHECK_EQ(int(levels.activations()), 2);
    bool switch_land = false, streaming = false;
    for (const std::string& line : levels.log())
        if (line.find("SwitchLand") != std::string::npos) switch_land = true;
    for (const std::string& line : levels.log())
        if (line.find("level streaming") != std::string::npos) streaming = true;
    CHECK(switch_land);
    CHECK(streaming);
}

TEST(kismet_switch_indices_selects_one_output) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "SwitchSequence");
    Object* event = b.make("Engine.SeqEvent_RemoteEvent", seq, "Event");
    Object* sw = b.make("Engine.SeqAct_Switch", seq, "Switch");
    Object* a0 = b.make("Engine.SeqAct_SetBool", seq, "Link0");
    Object* a1 = b.make("Engine.SeqAct_SetBool", seq, "Link1");
    Object* v0 = b.make("Engine.SeqVar_Bool", seq, "Var0");
    Object* v1 = b.make("Engine.SeqVar_Bool", seq, "Var1");
    CHECK(seq && event && sw && a0 && a1 && v0 && v1);
    if (!seq || !event || !sw || !a0 || !a1 || !v0 || !v1) return;
    Builder::add_object(seq, "SequenceObjects", event);
    Builder::add_object(seq, "SequenceObjects", sw);
    Builder::add_object(seq, "SequenceObjects", a0);
    Builder::add_object(seq, "SequenceObjects", a1);
    Builder::add_object(seq, "SequenceObjects", v0);
    Builder::add_object(seq, "SequenceObjects", v1);
    Builder::set_name(event, "EventName", "SwitchEvent");
    Builder::set_int(sw, "LinkCount", 2);
    Builder::set_int_array(sw, "Indices", {1});
    Builder::set_bool(a0, "DefaultValue", true);
    Builder::set_bool(a1, "DefaultValue", true);
    Builder::input(sw, 0, "In");
    Builder::output(event, 0, "Out", {{sw, 0}});
    Builder::output(sw, 0, "Link 1", {{a0, 0}});
    Builder::output(sw, 1, "Link 2", {{a1, 0}});
    Builder::variable(a0, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {v0}, true);
    Builder::variable(a1, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {v1}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    CHECK(k.adopt_sequence(seq, &err));
    CHECK(k.activate_event(event, nullptr, nullptr));
    k.tick(1.f / 30.f);
    CHECK(k.activations() >= 1);
    CHECK(Builder::get_int(v0, "bValue") == 0);
    CHECK(Builder::get_int(v1, "bValue") != 0);

    // In the retail lane Indices 1 fires Link 1, then increments to 2.
    struct RestoreExtent {
        bool previous = retail_extent_enabled();
        ~RestoreExtent() { set_retail_extent(previous); }
    } restore;
    set_retail_extent(true);
    Builder::set_int(v0, "bValue", 0);
    Builder::set_int(v1, "bValue", 0);
    Builder::set_int_array(sw, "Indices", {1});
    Builder::set_int(sw, "IncrementAmount", 1);
    Builder::set_bool(sw, "bLooping", true);
    Builder::set_bool(sw, "bAutoDisableLinks", true);
    CHECK(k.activate_input(sw, 0));
    k.tick(1.f / 30.f);
    CHECK(Builder::get_int(v0, "bValue") != 0);
    CHECK(Builder::get_int(v1, "bValue") == 0);
    CHECK(k.activate_input(sw, 0));
    k.tick(1.f / 30.f);
    CHECK(Builder::get_int(v1, "bValue") != 0);
    Builder::set_int(v0, "bValue", 0);
    CHECK(k.activate_input(sw, 0));
    k.tick(1.f / 30.f);
    CHECK(Builder::get_int(v0, "bValue") == 0); // wrapped to the disabled Link 1

    // Linked Index still advances even when the selected output is auto-disabled.
    Object* index = b.make("Engine.SeqVar_Int", seq, "SwitchLinkedIndex");
    CHECK(index);
    if (!index) return;
    Builder::set_int(index, "IntValue", 2);
    Builder::set_int_array(sw, "Indices", {1});
    Builder::variable(sw, 0, "Index", f.lk.find_class("Engine.SeqVar_Int"), {index}, true);
    CHECK(k.activate_input(sw, 0));
    k.tick(1.f / 30.f);
    CHECK(Builder::get_int(index, "IntValue") == 1);
}

TEST(kismet_playsound_waits_the_cue_duration) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "SoundSequence");
    Object* event = b.make("Engine.SeqEvent_RemoteEvent", seq, "Event");
    Object* op = b.make("Engine.SeqAct_PlaySound", seq, "PlaySound");
    Object* cue = b.make("Engine.SoundCue", seq, "Cue");
    Object* out = b.make("Engine.SeqAct_SetBool", seq, "OutAction");
    Object* fin = b.make("Engine.SeqAct_SetBool", seq, "FinishedAction");
    Object* vout = b.make("Engine.SeqVar_Bool", seq, "OutVar");
    Object* vfin = b.make("Engine.SeqVar_Bool", seq, "FinishedVar");
    CHECK(seq && event && op && cue && out && fin && vout && vfin);
    if (!seq || !event || !op || !cue || !out || !fin || !vout || !vfin) return;
    for (Object* o : {event, op, cue, out, fin, vout, vfin})
        Builder::add_object(seq, "SequenceObjects", o);
    Builder::set_name(event, "EventName", "SoundEvent");
    Builder::set_float(cue, "Duration", 0.2f);
    Builder::set_object(op, "PlaySound", cue);
    Builder::set_bool(out, "DefaultValue", true);
    Builder::set_bool(fin, "DefaultValue", true);
    Builder::input(op, 0, "Play");
    Builder::input(out, 0, "In");
    Builder::input(fin, 0, "In");
    Builder::output(event, 0, "Out", {{op, 0}});
    Builder::output(op, 0, "Out", {{out, 0}});
    Builder::output(op, 1, "Finished", {{fin, 0}});
    Builder::variable(out, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {vout}, true);
    Builder::variable(fin, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {vfin}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    CHECK(k.adopt_sequence(seq, &err));
    CHECK(k.activate_event(event, nullptr, nullptr));
    k.tick(1.f / 30.f);  // activates the sound; Out impulse set
    k.tick(1.f / 30.f);  // Out reaches OutAction
    CHECK(Builder::get_int(vout, "bValue") != 0);
    CHECK(Builder::get_int(vfin, "bValue") == 0);
    for (int i = 0; i < 8; ++i) k.tick(1.f / 30.f);
    CHECK(Builder::get_int(vfin, "bValue") != 0);
}

TEST(kismet_used_event_range_and_facing) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "UsedSequence");
    Object* event = b.make("Engine.SeqEvent_Used", seq, "Used");
    Object* action = b.make("Engine.SeqAct_SetBool", seq, "UsedAction");
    Object* value = b.make("Engine.SeqVar_Bool", seq, "UsedVar");
    Object* user = b.make("Engine.Pawn", seq, "User");
    Object* target = b.make("Engine.Actor", seq, "Target");
    CHECK(seq && event && action && value && user && target);
    if (!seq || !event || !action || !value || !user || !target) return;
    for (Object* o : {event, action, value, user, target})
        Builder::add_object(seq, "SequenceObjects", o);
    Builder::set_bool(event, "bPlayerOnly", false);
    Builder::set_bool(event, "bAimToInteract", true);
    Builder::set_float(event, "InteractDistance", 128.f);
    Builder::set_object(event, "Originator", target);
    Builder::set_bool(action, "DefaultValue", true);
    Builder::input(action, 0, "In");
    Builder::output(event, 0, "Used", {{action, 0}});
    Builder::variable(action, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {value}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    CHECK(k.adopt_sequence(seq, &err));
    Builder::set_location(user, 0.f, 0.f, 0.f);
    Builder::set_location(target, 100.f, 0.f, 0.f);
    Builder::set_yaw(user, 0);  // facing +X, target ahead
    CHECK(k.used_check(event, target, user));
    CHECK_EQ(int(k.event_activations()), 1);
    // Behind the user: same distance, rejected by bAimToInteract.
    Builder::set_yaw(user, int16_t(-32768));
    CHECK(!k.used_check(event, target, user));
    // Out of range: ahead again, 200 units away.
    Builder::set_yaw(user, 0);
    Builder::set_location(target, 200.f, 0.f, 0.f);
    CHECK(!k.used_check(event, target, user));
    CHECK_EQ(int(k.event_activations()), 1);
    k.tick(1.f / 30.f);
    CHECK(Builder::get_int(value, "bValue") != 0);
}

bool load_sequence_classes(Linker& lk, InstanceStats& inst) {
    // Core and Engine alone suffice. Also exercise this on the staged SP01
    // packages when the optional console fixtures are absent.
    const char* staged = std::getenv("ME_SP01_DATA");
    if (!staged && skip_if_no_data()) return false;
    const auto dir = staged ? std::string(staged) + "/plain" : std::string(kDataDir);
    for (const char* name : {"Core", "Engine"}) {
        std::string err;
        auto pkg = Package::load_file(dir + "/" + name + ".upk", &err);
        if (!pkg) throw std::runtime_error(err);
        lk.add_package(std::move(pkg));
    }
    lk.link();
    instantiate_all(lk, &inst);
    return true;
}

TEST(kismet_named_variables_keep_live_names_order_and_scope_on_unload) {
    Linker lk;
    InstanceStats inst;
    if (!load_sequence_classes(lk, inst)) return;
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    Builder b{lk, vm, world};
    Kismet k(lk, vm, world);
    k.register_natives();
    auto* root = b.make("Engine.Sequence", nullptr, "Root");
    auto* child = b.make("Engine.Sequence", root, "Child");
    auto* parent = b.make("Engine.SeqVar_Bool", root, "ParentValue");
    auto* action = b.make("Engine.SeqAct_SetBool", child, "Write");
    auto* named = b.make("Engine.SeqVar_Named", child, "Alias");
    auto* first = b.make("Engine.SeqVar_Bool", child, "First");
    auto* second = b.make("Engine.SeqVar_Bool", child, "Second");
    CHECK(root && child && parent && action && named && first && second);
    if (!root || !child || !parent || !action || !named || !first || !second) return;
    Builder::add_object(root, "SequenceObjects", child);
    Builder::add_object(root, "SequenceObjects", parent);
    Builder::set_object(child, "ParentSequence", root);
    for (auto* o : {action, first, named, second}) {
        Builder::add_object(child, "SequenceObjects", o);
        Builder::set_object(o, "ParentSequence", child);
    }
    Builder::set_name(parent, "VarName", "Switch");
    Builder::set_name(second, "VarName", "Switch");
    Builder::set_name(named, "FindVarName", "Switch");
    Builder::set_bool(action, "DefaultValue", true);
    Builder::input(action, 0, "In");
    Builder::variable(action, 0, "Target", lk.find_class("Engine.SeqVar_Bool"), {named}, true);
    CHECK(k.adopt_sequence(root, nullptr));
    auto write = [&](Object* expected) {
        for (auto* v : {first, second, parent}) Builder::set_int(v, "bValue", 0);
        k.force_input(action, 0);
        k.tick(1.f / 30.f);
        for (auto* v : {first, second, parent})
            CHECK_EQ(Builder::get_int(v, "bValue"), int(v == expected));
        CHECK(world.script_errors().empty());
    };
    write(second);
    // The first variable was unnamed at collection. Earlier duplicates win,
    // even after a script changes the name back and forth.
    std::mt19937 rng(3921);
    for (int i = 0; i < 64; ++i) {
        const bool a = rng() & 1, b_matches = rng() & 1;
        Builder::set_name(first, "VarName", a ? "Switch" : "Other");
        Builder::set_name(second, "VarName", b_matches ? "Switch" : "Other");
        write(a ? first : b_matches ? second : parent);
    }
    Builder::set_name(first, "VarName", "Switch");
    Builder::set_name(second, "VarName", "Switch");
    k.remove_level({first});
    write(second);
    k.remove_level({second});
    write(parent);
    Builder::set_name(named, "FindVarName", "Missing");
    write(nullptr);
}

// A long tick can name the op that took the time.
TEST(kismet_names_the_slow_ops_of_a_tick) {
    Linker lk;
    InstanceStats inst;
    if (!load_sequence_classes(lk, inst)) return;
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    Builder b{lk, vm, world};
    auto* seq = b.make("Engine.Sequence", nullptr, "Root");
    auto* event = b.make("Engine.SeqEvent_RemoteEvent", seq, "Event");
    auto* delay = b.make("Engine.SeqAct_Delay", seq, "Delay");
    CHECK(seq && event && delay);
    if (!seq || !event || !delay) return;
    for (auto* op : {event, delay}) {
        Builder::add_object(seq, "SequenceObjects", op);
        Builder::set_object(op, "ParentSequence", seq);
    }
    Builder::set_float(delay, "Duration", 1.f);
    Builder::input(delay, 0, "Start");
    Builder::output(event, 0, "Out", {{delay, 0}});
    Kismet k(lk, vm, world);
    k.register_natives();
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_output_link(event, 0));
    for (const int input : {0, -1}) {  // started by the event, then updated
        k.slow_op_us = 0;
        k.tick(1.f / 30.f);
        const auto ops = k.take_slow_ops();
        // In the order of the PC a delay is also updated in the tick that starts it.
        const bool both = !input && lk.profile() == GameProfile::MirrorsEdge;
        CHECK_EQ(int(ops.size()), both ? 2 : 1);
        if (!ops.empty()) CHECK(ops[0].path == delay->path() && ops[0].input == input);
        if (both && ops.size() == 2) CHECK(ops[1].path == delay->path() && ops[1].input == -1);
    }
    k.slow_op_us = 1000000;
    k.tick(1.f / 30.f);
    CHECK(k.take_slow_ops().empty());  // fast enough
    k.slow_op_us = -1;
    k.tick(1.f / 30.f);
    CHECK(k.take_slow_ops().empty());
}

TEST(kismet_parked_output_survives_inactive_ticks_and_vm_pin_write) {
    Linker lk;
    InstanceStats inst;
    if (!load_sequence_classes(lk, inst)) return;
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    Builder b{lk, vm, world};
    auto* root = b.make("Engine.Sequence", nullptr, "Root");
    auto* nested = b.make("Engine.Sequence", root, "Nested");
    auto* event = b.make("Engine.SeqEvent_RemoteEvent", nested, "Event");
    auto* action = b.make("Engine.SeqAct_SetBool", nested, "Action");
    CHECK(root && nested && event && action);
    if (!root || !nested || !event || !action) return;
    Builder::add_object(root, "SequenceObjects", nested);
    Builder::set_object(nested, "ParentSequence", root);
    for (auto* op : {event, action}) {
        Builder::add_object(nested, "SequenceObjects", op);
        Builder::set_object(op, "ParentSequence", nested);
    }
    Builder::input(action, 0, "In");
    Builder::output(event, 0, "Out", {{action, 0}});
    Kismet k(lk, vm, world);
    k.use_scan_order(true);  // only this order leaves an output waiting between two ticks
    k.register_natives();
    CHECK(k.adopt_sequence(root, nullptr));
    auto tick = [&] { k.tick(1.f / 30.f); };
    Builder::set_bool(nested, "bActive", true);
    tick();
    Builder::set_bool(nested, "bActive", false);
    CHECK(k.activate_output_link(event, 0));
    tick();
    tick();
    CHECK_EQ(k.activations(), 0);
    Builder::set_bool(nested, "bActive", true);
    tick();
    CHECK_EQ(k.activations(), 1);
    tick();
    tick();

    // EX_LetBool OutputLinks[0].bHasImpulse = true, with no native activation.
    auto* outputs = Builder::prop(event, "OutputLinks");
    auto* link = prop_struct_type(prop_inner(outputs));
    auto* pin = link->find_prop(names().make("bHasImpulse"));
    CHECK(pin);
    if (!pin) return;
    std::vector<uint8_t> code{EX_LetBool, EX_StructMember};
    auto operand = [&](const Object* obj) {
        const auto at = code.size();
        code.resize(at + Linker::kScriptPtrSize);
        std::memcpy(code.data() + at, &obj->id, 4);
    };
    operand(pin);
    operand(link);
    code.insert(code.end(), {0, 1, EX_DynArrayElement, EX_IntZero, EX_InstanceVariable});
    operand(outputs);
    code.push_back(EX_True);
    Frame frame;
    frame.object = event;
    frame.code = code.data();
    frame.code_size = int32_t(code.size());
    vm.step(frame, event, nullptr);
    tick();
    tick();
    CHECK_EQ(k.activations(), 2);

    // The sleeping sequence must not acknowledge the VM write. Its eventual
    // wake changes only bActive, without another output or event activation.
    Builder::set_bool(nested, "bActive", false);
    frame.ip = 0;
    vm.step(frame, event, nullptr);
    tick();
    tick();
    CHECK_EQ(k.activations(), 2);
    Builder::set_bool(nested, "bActive", true);
    tick();
    CHECK_EQ(k.activations(), 3);
    tick();
    CHECK_EQ(k.activations(), 3);
}

TEST(kismet_pending_outputs_survive_same_size_level_replacement) {
    Linker lk;
    InstanceStats inst;
    if (!load_sequence_classes(lk, inst)) return;
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    Kismet k(lk, vm, world);
    k.register_natives();
    const auto old = build_one_event(lk, vm, world, "Old", "OldEvent");
    const auto kept = build_one_event(lk, vm, world, "Kept", "KeptEvent");
    const auto next = build_one_event(lk, vm, world, "Next", "NextEvent");
    CHECK(k.adopt_sequence(old.root, nullptr));
    CHECK(k.adopt_sequence(kept.root, nullptr));
    k.tick(1.f / 30.f);
    CHECK(k.activate_output_link(old.event, 0));
    CHECK(k.activate_output_link(kept.event, 0));
    k.remove_level({old.root, old.event, old.action});
    CHECK(k.adopt_sequence(next.root, nullptr));
    CHECK(k.activate_output_link(next.event, 0));
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK_EQ(Builder::get_int(old.action, "ActivateCount"), 0);
    CHECK_EQ(Builder::get_int(kept.action, "ActivateCount"), 1);
    CHECK_EQ(Builder::get_int(next.action, "ActivateCount"), 1);
}

TEST(kismet_checkpoint_restores_pending_pin_after_schedule_went_idle) {
    Linker lk;
    InstanceStats inst;
    if (!load_sequence_classes(lk, inst)) return;
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    Builder b{lk, vm, world};
    auto* root = b.make("Engine.Sequence", nullptr, "CheckpointRoot");
    auto* action = b.make("Engine.SeqAct_SetBool", root, "Target");
    // Restore resolves graph objects by package path. Use the linked Gate
    // default in this private linker as a resolvable source for the saved pin.
    auto* gate = lk.find_class("Engine.SeqAct_Gate");
    auto* source = gate ? gate->cdo : nullptr;
    CHECK(root && action && source && lk.find(source->path()) == source);
    if (!root || !action || !source) return;
    Builder::add_object(root, "SequenceObjects", source);
    Builder::add_object(root, "SequenceObjects", action);
    Builder::input(action, 0, "In");
    Builder::output(source, 0, "Out", {{action, 0}});
    Kismet k(lk, vm, world);
    k.use_scan_order(true);  // only this order leaves an output waiting between two ticks
    k.register_natives();
    CHECK(k.adopt_sequence(root, nullptr));
    k.tick(1.f / 30.f);
    CHECK(k.activate_output_link(source, 0));
    const auto saved = k.checkpoint_capture();
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK_EQ(k.activations(), 1);
    k.checkpoint_restore(saved, [&](const std::string& path) { return lk.find(path); });
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK_EQ(k.activations(), 2);
}

// Mirror's Edge: an action linked to a list acts on every object of the list (0x00e25e30), not on the first one.
TEST(kismet_action_on_an_object_list_reaches_every_object) {
    Linker lk;
    InstanceStats inst;
    if (!load_sequence_classes(lk, inst)) return;
    if (lk.profile() != GameProfile::MirrorsEdge) return amrtest::skip("needs the packages of Mirror's Edge");
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    Builder b{lk, vm, world};
    auto* root = b.make("Engine.Sequence", nullptr, "ListRoot");
    auto* list = b.make("Engine.SeqVar_ObjectList", root, "Pieces");
    auto* plain = b.make("Engine.SeqVar_Object", root, "Other");
    CHECK(root && list && plain);
    if (!root || !list || !plain) return;
    std::vector<Object*> objects;
    for (const char* name : {"A", "B", "C", "D"}) objects.push_back(b.make("Engine.SeqVar_Object", root, name));
    for (int i = 0; i < 3; ++i) Builder::add_object(list, "ObjList", objects[i]);
    Builder::set_object(list, "ObjValue", objects[0]);  // the editor leaves the first one here
    Builder::set_object(plain, "ObjValue", objects[3]);
    Kismet k(lk, vm, world);
    k.register_natives();
    for (const char* type : {"Engine.SeqAct_SetPhysics", "Engine.SeqAct_ToggleHidden", "Engine.SeqAct_Destroy"}) {
        auto* action = b.make(type, root, "Action");
        CHECK(action);
        if (!action) return;
        Builder::set_object(action, "ParentSequence", root);
        Builder::variable(action, 0, "Target", lk.find_class("Engine.SeqVar_Object"), {list, plain}, false, "Targets");
        k.populate_variables(action);
        const auto& targets = *Builder::array(action, "Targets");
        CHECK_EQ(targets.num, 4);
        for (int i = 0; i < targets.num && i < 4; ++i) CHECK(static_cast<Object**>(targets.data)[i] == objects[i]);
        CHECK(k.linked_object_values(action, "Target") == objects);
    }
}

// Mirror's Edge runs the chain of an action whole, the last queued first
// (0x00e11ae0). The objects are listed backwards, so a scan in their order
// would need one tick for each link.
TEST(kismet_chain_runs_depth_first_in_one_tick) {
    Linker lk;
    InstanceStats inst;
    if (!load_sequence_classes(lk, inst)) return;
    if (lk.profile() != GameProfile::MirrorsEdge) return amrtest::skip("needs the packages of Mirror's Edge");
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    Builder b{lk, vm, world};
    auto* root = b.make("Engine.Sequence", nullptr, "ChainRoot");
    auto* event = b.make("Engine.SeqEvent_RemoteEvent", root, "Event");
    auto* nested = b.make("Engine.Sequence", root, "Inside");
    auto* entry = b.make("Engine.SeqEvent_SequenceActivated", nested, "Entry");
    auto* finish = b.make("Engine.SeqAct_FinishSequence", nested, "Finish");
    auto* wait = b.make("Engine.SeqAct_Delay", root, "Wait");
    auto* loop = b.make("Engine.SeqAct_SetBool", root, "Loop");
    std::vector<Object*> set;
    for (const char* name : {"SetA", "SetB", "SetC", "SetD", "SetE"})
        set.push_back(b.make("Engine.SeqAct_SetBool", root, name));
    CHECK(root && event && nested && entry && finish && wait && loop && set[4]);
    if (!root || !event || !nested || !entry || !finish || !wait || !loop || !set[4]) return;
    std::vector<Object*> listed{nested, wait, loop, set[4], set[3], set[2], set[1], set[0], event};
    for (auto* op : listed) {
        Builder::add_object(root, "SequenceObjects", op);
        Builder::set_object(op, "ParentSequence", root);
    }
    for (auto* op : {finish, entry}) {
        Builder::add_object(nested, "SequenceObjects", op);
        Builder::set_object(op, "ParentSequence", nested);
    }
    for (auto* op : {set[0], set[1], set[2], set[3], set[4], loop, wait}) Builder::input(op, 0, "In");
    Builder::input(nested, 0, "In", entry);
    Builder::output(entry, 0, "Out", {{finish, 0}});
    Builder::input(finish, 0, "In");
    // Event -> A -> B -> C, and Event -> D. E stands behind D with a delay,
    // behind the nested sequence and behind the wait.
    Builder::output(event, 0, "Out", {{set[0], 0}, {set[3], 0}});
    Builder::output(set[0], 0, "Out", {{set[1], 0}});
    Builder::output(set[1], 0, "Out", {{set[2], 0}});
    Builder::output(set[3], 0, "Out", {{set[4], 0}}, false, 0.05f);
    Builder::output(loop, 0, "Out", {{loop, 0}});
    Builder::output(wait, 0, "Finished", {{set[2], 0}});
    Builder::output(nested, 0, "Finished", {{set[1], 0}}, false, 5.f);
    Property* links = Builder::prop(nested, "OutputLinks");
    Property* linked = prop_struct_type(prop_inner(links))->find_prop(names().make("LinkedOp"));
    CHECK(linked);
    if (!linked) return;
    std::memcpy(static_cast<uint8_t*>(Builder::array(nested, "OutputLinks")->data) + linked->offset, &finish,
                sizeof finish);
    Builder::set_float(wait, "Duration", 0.f);

    Kismet k(lk, vm, world);
    k.register_natives();
    k.set_trace(true);
    CHECK(k.adopt_sequence(root, nullptr));
    k.tick(1.f / 30.f);
    size_t seen = 0;
    // The actions that started since the last call, by the end of their name.
    const auto started = [&] {
        std::string out;
        const auto& lines = k.trace_lines();
        for (; seen < lines.size(); ++seen) {
            const auto& line = lines[seen].second;
            if (line.find(" activate ") == std::string::npos) continue;
            for (const char* name : {"SetA", "SetB", "SetC", "SetD", "SetE", "Finish", "Inside", "Wait", "Loop"})
                // The class of the action has "SetB" in its name too.
                if (line.find(" " + std::string(name) + " [") != std::string::npos) (out += out.empty() ? "" : " ") += name;
        }
        return out;
    };
    const auto tick = [&] {
        k.tick(1.f / 30.f);
        return started();
    };
    started();
    // One tick for the chain; the first link and all behind it come first.
    k.activate_output_link(event, 0);
    CHECK(tick() == "SetA SetB SetC SetD");
    CHECK(tick() == "");
    CHECK(tick() == "SetE");  // 0.05 s after D
    // A wait does not count down in the tick that starts it (0x00e088e5).
    k.force_input(wait, 0);
    CHECK(tick() == "Wait");
    CHECK(tick() == "SetC");
    // A sequence runs after the actions of its parent, in the same tick. What
    // it finishes waits for the parent, but not for the delay of the link.
    k.force_input(nested, 0);
    CHECK(tick() == "Inside Finish");
    CHECK(tick() == "SetB SetC");
    CHECK(tick() == "");
    // An action that starts itself stops at the 999 steps of one tick, and
    // goes on in the next one.
    const int before = k.activations();
    k.force_input(loop, 0);
    k.tick(1.f / 30.f);
    CHECK_EQ(k.activations() - before, 999);
    k.tick(1.f / 30.f);
    CHECK_EQ(k.activations() - before, 2 * 999);
}

TEST(kismet_event_on_inactive_nested_sequence_fires_its_output) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* root = b.make("Engine.Sequence", nullptr, "Root");
    Object* nested = b.make("Engine.Sequence", root, "Nested");
    Object* event = b.make("Engine.SeqEvent_RemoteEvent", nested, "Event");
    Object* action = b.make("Engine.SeqAct_SetBool", nested, "Action");
    Object* value = b.make("Engine.SeqVar_Bool", nested, "Var");
    CHECK(root && nested && event && action && value);
    if (!root || !nested || !event || !action || !value) return;
    Builder::add_object(root, "SequenceObjects", nested);
    Builder::add_object(nested, "SequenceObjects", event);
    Builder::add_object(nested, "SequenceObjects", action);
    Builder::add_object(nested, "SequenceObjects", value);
    Builder::set_name(event, "EventName", "NestedEvent");
    Builder::set_bool(action, "DefaultValue", true);
    Builder::input(action, 0, "In");
    Builder::output(event, 0, "Out", {{action, 0}});
    Builder::variable(action, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {value}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    k.register_natives();
    std::string err;
    CHECK(k.adopt_sequence(root, &err));
    CHECK(k.activate_event(event, nullptr, nullptr));
    k.tick(1.f / 30.f);
    CHECK(Builder::get_int(value, "bValue") != 0);
}

TEST(kismet_remote_event_broadcast_reaches_all_loaded_receivers) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* root = b.make("Engine.Sequence", nullptr, "BroadcastRoot");
    Object* streamed = b.make("Engine.Sequence", nullptr, "BroadcastStreamed");
    Object* send = b.make("Engine.SeqAct_ActivateRemoteEvent", root, "Broadcast");
    Object* disabled = b.make("Engine.SeqEvent_RemoteEvent", root, "Disabled");
    Object* local = b.make("Engine.SeqEvent_RemoteEvent", root, "LocalListener");
    Object* remote = b.make("Engine.SeqEvent_RemoteEvent", streamed, "StreamedListener");
    Object* unrelated = b.make("Engine.SeqEvent_RemoteEvent", streamed, "Unrelated");
    CHECK(root && streamed && send && disabled && local && remote && unrelated);
    if (!root || !streamed || !send || !disabled || !local || !remote || !unrelated) return;
    for (Object* op : {send, disabled, local})
        Builder::add_object(root, "SequenceObjects", op);
    for (Object* op : {remote, unrelated})
        Builder::add_object(streamed, "SequenceObjects", op);
    for (Object* op : {send, disabled, local, remote})
        Builder::set_name(op, "EventName", "BroadcastTest");
    for (Object* ev : {disabled, local, remote, unrelated}) {
        Builder::set_bool(ev, "bEnabled", ev != disabled);
        Builder::set_int(ev, "MaxTriggerCount", 0);
    }
    Builder::set_name(unrelated, "EventName", "UnrelatedTest");

    Kismet k(f.lk, *f.vm, *f.world);
    CHECK(k.adopt_sequence(root, nullptr));
    CHECK(k.activate_input(send, 0));
    CHECK_EQ(Builder::get_int(local, "TriggerCount"), 1);
    CHECK_EQ(Builder::get_int(remote, "TriggerCount"), 0);

    CHECK_EQ(k.add_level_package("StreamedTest", {streamed}), size_t(1));
    CHECK(k.activate_input(send, 0));
    CHECK_EQ(Builder::get_int(local, "TriggerCount"), 2);
    CHECK_EQ(Builder::get_int(remote, "TriggerCount"), 1);
    CHECK_EQ(Builder::get_int(disabled, "TriggerCount"), 0);
    CHECK_EQ(Builder::get_int(unrelated, "TriggerCount"), 0);

    k.remove_level({streamed, remote, unrelated});
    CHECK(k.activate_input(send, 0));
    CHECK_EQ(Builder::get_int(local, "TriggerCount"), 3);
    CHECK_EQ(Builder::get_int(remote, "TriggerCount"), 1);
}

TEST(kismet_prefab_dispatches_only_the_selected_input_event) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* root = b.make("Engine.Sequence", nullptr, "PrefabRoot");
    Object* prefab = b.make("Engine.PrefabSequenceContainer", root, "Prefab");
    Object* first = b.make("Engine.SeqEvent_SequenceActivated", prefab, "First");
    Object* second = b.make("Engine.SeqEvent_SequenceActivated", prefab, "Second");
    CHECK(root && prefab && first && second);
    if (!root || !prefab || !first || !second) return;
    Builder::add_object(root, "SequenceObjects", prefab);
    Builder::set_object(prefab, "ParentSequence", root);
    for (Object* entry : {first, second}) {
        Builder::add_object(prefab, "SequenceObjects", entry);
        Builder::set_object(entry, "ParentSequence", prefab);
        Builder::set_bool(entry, "bEnabled", true);
    }
    Builder::input(prefab, 0, "Start", first);
    Builder::input(prefab, 1, "Continue", second);
    Builder::input(prefab, 2, "Disabled", second, 0.f, true);
    Builder::input(prefab, 3, "Unbound");

    Kismet k(f.lk, *f.vm, *f.world);
    CHECK(k.adopt_sequence(root, nullptr));
    CHECK(!k.activate_input(prefab, 4));
    CHECK(!k.activate_input(prefab, 3));
    CHECK(!k.activate_input(prefab, 2));
    CHECK(!Builder::get_bool(prefab, "bActive"));
    CHECK(k.activate_input(prefab, 1));
    CHECK(Builder::get_bool(prefab, "bActive"));
    CHECK_EQ(Builder::get_int(first, "TriggerCount"), 0);
    CHECK_EQ(Builder::get_int(second, "TriggerCount"), 1);
    CHECK(k.activate_input(prefab, 0));
    CHECK_EQ(Builder::get_int(first, "TriggerCount"), 1);
    CHECK_EQ(Builder::get_int(second, "TriggerCount"), 1);
}

TEST(kismet_link_delays_wait_for_both_connectors_and_cancel_on_unload) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* root = b.make("Engine.Sequence", nullptr, "DelayRoot");
    Object* streamed = b.make("Engine.Sequence", nullptr, "DelayStreamed");
    Object* source = b.make("Engine.SeqEvent_RemoteEvent", root, "DelaySource");
    Object* target = b.make("Engine.SeqAct_SetBool", streamed, "DelayTarget");
    Object* value = b.make("Engine.SeqVar_Bool", streamed, "DelayValue");
    CHECK(root && streamed && source && target && value);
    if (!root || !streamed || !source || !target || !value) return;
    Builder::add_object(root, "SequenceObjects", source);
    Builder::add_object(streamed, "SequenceObjects", target);
    Builder::add_object(streamed, "SequenceObjects", value);
    Builder::set_bool(source, "bEnabled", true);
    Builder::set_int(source, "MaxTriggerCount", 0);
    Builder::set_bool(target, "DefaultValue", true);
    Builder::input(target, 0, "In", nullptr, .125f);
    Builder::output(source, 0, "Out", {{target, 0}}, false, .25f);
    Builder::variable(target, 0, "Target", f.lk.find_class("Engine.SeqVar_Bool"), {value}, true);

    Kismet k(f.lk, *f.vm, *f.world);
    CHECK(k.adopt_sequence(root, nullptr));
    CHECK_EQ(k.add_level_package("DelayStreamed", {streamed}), size_t(1));
    CHECK(k.activate_event(source, nullptr, nullptr));
    k.tick(.125f);
    k.tick(.25f);
    CHECK_EQ(Builder::get_int(value, "bValue"), 0);
    k.tick(.125f);
    CHECK_EQ(Builder::get_int(value, "bValue"), 1);

    Builder::set_int(value, "bValue", 0);
    CHECK(k.activate_event(source, nullptr, nullptr));
    k.tick(.125f);
    k.remove_level({streamed, target, value});
    CHECK_EQ(k.add_level_package("DelayStreamed", {streamed}), size_t(1));
    k.tick(.5f);
    CHECK_EQ(Builder::get_int(value, "bValue"), 0);
}

}  // namespace

TEST(kismet_check_activate_consumes_indices_and_optional_priority) {
    if (skip_if_no_data()) return;
    Fixture& f = fixture();
    CHECK(f.ok);
    if (!f.ok) return;
    Builder b = f.builder();
    Object* seq = b.make("Engine.Sequence", nullptr, "IndexSequence");
    Object* ev = b.make("Engine.SeqEvent_RemoteEvent", seq, "IndexedEvent");
    Object* a = b.make("Engine.SeqAct_SetBool", seq, "First");
    Object* c = b.make("Engine.SeqAct_SetBool", seq, "Second");
    CHECK(seq && ev && a && c);
    if (!seq || !ev || !a || !c) return;
    for (Object* obj : {ev, a, c}) Builder::add_object(seq, "SequenceObjects", obj);
    Builder::set_int(ev, "MaxTriggerCount", 0);
    Builder::set_float(ev, "ReTriggerDelay", 0);
    Builder::set_int(ev, "bPlayerOnly", 0);
    Builder::input(a, 0, "In"); Builder::input(c, 0, "In");
    Builder::output(ev, 0, "First", {{a, 0}});
    Builder::output(ev, 1, "Second", {{c, 0}});
    register_kismet_natives(*f.vm, *f.world);
    Kismet& k = *f.world->kismet();
    std::string err;
    CHECK(k.adopt_sequence(seq, &err));
    f.world->begin_play();
    for (int selected : {0, 1, -1}) {
        auto* fn = f.lk.find_function(ev->cls, names().make("CheckActivate"));
        CHECK(fn != nullptr);
        if (!fn) return;
        std::vector<uint8_t> storage(size_t(fn->props_size), 0);
        auto fill = [&](uint8_t* parms) {
            auto* ip = fn->find_prop(names().make("ActivateIndices"));
            auto* top = fn->find_prop(names().make("bPushTop"));
            auto* originator = fn->find_prop(names().make("InOriginator"));
            CHECK(ip && top && originator);
            if (!ip || !top || !originator) return;
            std::memcpy(parms + originator->offset, &seq, sizeof seq);
            auto* arr = reinterpret_cast<ScriptArray*>(parms + ip->offset);
            if (selected >= 0) {
                array_resize(*arr, 1, 4);
                std::memcpy(arr->data, &selected, 4);
            }
            bool_set(top, parms + top->offset, true);
        };
        fill(storage.data());
        Frame frame; frame.node = fn; frame.object = ev;
        frame.parm_buffer = true; frame.locals = storage.data();
        uint32_t result = 0;
        try {
            f.vm->native_of(fn)(*f.vm, frame, ev, reinterpret_cast<uint8_t*>(&result));
        } catch (const VmError& e) {
            std::printf("    CheckActivate: %s\n", e.message.c_str());
            CHECK(false);
        }
        CHECK(result != 0);
        for (Property* p : fn->own_props)
            if (prop_owns_memory(p)) prop_destroy(p, storage.data() + p->offset);
        k.tick(1.f / 30.f);
        CHECK_EQ(Builder::get_int(a, "ActivateCount"), selected < 0 ? 2 : 1);
        CHECK_EQ(Builder::get_int(c, "ActivateCount"), selected == 0 ? 0 : selected == 1 ? 1 : 2);
    }
    CHECK(f.world->event_errors().empty());
}

TEST(kismet_cooked_global_event_reaches_persistent_and_streamed_sequences) {
    if (skip_if_no_data()) return;
    Linker lk;
    InstanceStats inst;
    const bool loaded = load_and_link({"Core", "Engine", "Chapter1_L1_P"}, &lk, &inst);
    CHECK(loaded);
    if (!loaded) return;
    Object sublevel;
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    register_engine_actor_natives(vm, world);
    register_kismet_natives(vm, world);
    std::string err;
    CHECK(world.adopt_levels({"Chapter1_L1_P"}, &err));
    if (!world.world_info()) return;
    world.prepare_begin_play();
    Kismet& k = *world.kismet();
    Builder b{lk, vm, world};

    Object* level = world.world_info()->outer;
    sublevel.cls = level->cls;
    sublevel.name = names().make("StreamedLevel");
    Object* streamed = b.make("Engine.Sequence", &sublevel, "StreamedRoot");
    Object* root = b.make("Engine.Sequence", level, "GameRoot");
    Object* nested = b.make("Engine.Sequence", root, "Nested");
    Object* other = b.make("Engine.Sequence", level, "Unrelated");
    Object* actor = b.make("Engine.Actor", level, "Sender");
    CHECK(streamed && root && nested && other && actor);
    if (!streamed || !root || !nested || !other || !actor) return;
    Builder::set_object(actor, "WorldInfo", world.world_info());
    Builder::set_object(nested, "ParentSequence", root);
    Builder::add_object(root, "SequenceObjects", nested);

    auto make_event = [&](Object* seq) {
        Object* event = b.make("Engine.SeqEvent_RemoteEvent", seq, "Receiver");
        Builder::set_bool(event, "bEnabled", true);
        Builder::set_bool(event, "bPlayerOnly", false);
        Builder::set_int(event, "MaxTriggerCount", 0);
        Builder::set_float(event, "ReTriggerDelay", 0);
        Builder::add_object(seq, "SequenceObjects", event);
        return event;
    };
    Object* local_event = make_event(nested);
    Object* streamed_event = make_event(streamed);
    Object* other_event = make_event(other);
    CHECK(local_event && streamed_event && other_event);
    if (!local_event || !streamed_event || !other_event) return;

    Object* action = b.make("Engine.SeqAct_SetBool", nested, "TriggeredAction");
    CHECK(action);
    if (!action) return;
    Builder::add_object(nested, "SequenceObjects", action);
    Builder::input(action, 0, "In");
    Builder::output(local_event, 1, "Selected", {{action, 0}});

    CHECK(k.adopt_sequence(streamed, &err));
    CHECK(k.adopt_sequence(root, &err));
    CHECK(k.adopt_sequence(other, &err));
    Class* receiver_class = local_event->cls;
    Class* sequence_class = root->cls;
    CHECK(k.find_seq_objects_by_class(root, sequence_class, false) ==
          (std::vector<Object*>{nested, streamed}));
    CHECK(k.find_seq_objects_by_class(nested, receiver_class, true) ==
          (std::vector<Object*>{local_event}));

    auto trigger = [&]() {
        bool triggered = false;
        CHECK(world.event_parms(actor, "TriggerGlobalEventClass",
            [&](Function* fn, uint8_t* parms) {
                Property* event_class = fn->find_prop(names().make("InEventClass"));
                Property* instigator = fn->find_prop(names().make("InInstigator"));
                Property* index = fn->find_prop(names().make("ActivateIndex"));
                int32_t output = 1;
                std::memcpy(parms + event_class->offset, &receiver_class, sizeof receiver_class);
                std::memcpy(parms + instigator->offset, &actor, sizeof actor);
                std::memcpy(parms + index->offset, &output, sizeof output);
            },
            [&](Function* fn, const uint8_t* parms) {
                triggered = bool_get(fn->return_prop, parms + fn->return_prop->offset);
            }));
        CHECK(triggered);
    };
    trigger();
    CHECK_EQ(Builder::get_int(local_event, "TriggerCount"), 1);
    CHECK_EQ(Builder::get_int(streamed_event, "TriggerCount"), 1);
    CHECK_EQ(Builder::get_int(other_event, "TriggerCount"), 0);
    k.tick(1.f / 30.f);
    CHECK_EQ(Builder::get_int(action, "ActivateCount"), 1);

    k.remove_level({streamed, streamed_event});
    trigger();
    CHECK_EQ(Builder::get_int(local_event, "TriggerCount"), 2);
    CHECK_EQ(Builder::get_int(streamed_event, "TriggerCount"), 1);
    CHECK(world.event_errors().empty());
}

TEST(kismet_gfx_actions_and_commands_use_the_exact_movie_instance) {
    if (skip_if_no_data()) return;
    Linker lk;
    InstanceStats instances;
    CHECK(load_and_link({"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"},
                        &lk, &instances));
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    LocalPlayer player(world, vm);
    world.set_local_player(&player);
    register_kismet_natives(vm, world);
    register_gfx_natives(vm);
    Builder b{lk, vm, world};
    auto* root = b.make("Engine.Sequence", nullptr, "GFxTest");
    auto* info = b.make("GFxUI.GFxMovieInfo", nullptr, "weaponFound");
    auto* first = b.make("GFxUI.GFxMovie", nullptr, "FirstMovie");
    auto* second = b.make("GFxUI.GFxMovie", nullptr, "SecondMovie");
    auto* opened = b.make("GFxUI.GFxAction_OpenMovie", root, "Open");
    auto* failed = b.make("GFxUI.GFxAction_OpenMovie", root, "FailedOpen");
    auto* invoke = b.make("GFxUI.GFxAction_Invoke", root, "Invoke");
    auto* event = b.make("GFxUI.GFxEvent_FsCommand", root, "OnClose");
    auto* wrong = b.make("GFxUI.GFxEvent_FsCommand", root, "WrongMovie");
    auto* text = b.make("Engine.SeqVar_String", root, "CallbackArgument");
    CHECK(root && info && first && second && opened && failed && invoke && event && wrong && text);
    if (!root || !info || !first || !second || !opened || !failed || !invoke || !event || !wrong || !text)
        return;

    auto set_string = [](Object* o, const char* field, const char* value) {
        auto* p = Builder::prop(o, field);
        str_set(*reinterpret_cast<ScriptArray*>(o->props + p->offset), value);
    };
    for (auto* object : {opened, failed, invoke, event, wrong, text}) {
        Builder::add_object(root, "SequenceObjects", object);
        Builder::set_object(object, "ParentSequence", root);
    }
    for (auto* movie : {first, second}) Builder::set_object(movie, "MovieInfo", info);
    Builder::set_object(opened, "Movie", first);
    Builder::set_object(invoke, "Movie", first);
    Builder::set_object(event, "Movie", first);
    Builder::set_object(wrong, "Movie", second);
    Builder::set_bool(opened, "bTakeFocus", true);
    Builder::set_bool(opened, "bCaptureInput", true);
    for (auto* candidate : {event, wrong}) {
        Builder::set_bool(candidate, "bEnabled", true);
        set_string(candidate, "FSCommand", "onClose");
    }
    set_string(text, "StrValue", "stale");
    Builder::variable(event, 0, "Argument", text->cls, {text}, true);
    set_string(invoke, "MethodName", "found");
    auto* arg_prop = Builder::prop(invoke, "Arguments");
    auto* arg = Builder::grow(invoke, "Arguments", 1);
    auto* type = prop_struct_type(prop_inner(arg_prop));
    arg[type->find_prop(names().make("Type"))->offset] = 3;
    str_set(*reinterpret_cast<ScriptArray*>(arg + type->find_prop(names().make("S"))->offset), "1");

    Builder::output(opened, 0, "Success", {{invoke, 0}});
    Builder::output(opened, 1, "Failed", {});
    Builder::output(failed, 0, "Success", {{invoke, 0}});
    Builder::output(failed, 1, "Failed", {});
    auto impulse = [&](Object* op, int idx) {
        auto* p = Builder::prop(op, "OutputLinks");
        auto* inner = prop_inner(p);
        auto* slot = static_cast<uint8_t*>(Builder::array(op, "OutputLinks")->data) +
                     idx * prop_element_stride(inner);
        auto* f = prop_struct_type(inner)->find_prop(names().make("bHasImpulse"));
        return bool_get(f, slot + f->offset);
    };

    auto& k = *world.kismet();
    std::string err;
    CHECK(k.adopt_sequence(root, &err));
    CHECK(k.activate_input(failed, 0));
    CHECK(!impulse(failed, 0));
    CHECK(impulse(failed, 1));
    CHECK(k.activate_input(opened, 0));
    CHECK(impulse(opened, 0));
    CHECK(!impulse(opened, 1));
    CHECK(world.ui().focused() == first);
    k.tick(1.f / 30.f);
    CHECK(world.ui().runtime().page(1) == 1);

    auto* alice = b.make("AliceGame.AliceGFxFSCmdHandler", nullptr, "AliceHandler");
    CHECK(alice);
    if (!alice) return;
    Builder::set_object(first, "FSCmdHandler", alice);
    auto dismiss = [&] {
        for (int i = 0; i < 15; ++i) world.ui().tick();
        world.ui().set_buttons(ui_button(UiButton::Accept));
        world.ui().tick();
        CHECK(Builder::get_int(event, "TriggerCount") == 0);
        world.ui().set_buttons(0);
        world.ui().tick();
    };
    dismiss();
    CHECK(Builder::get_int(event, "TriggerCount") == 0);
    CHECK(str_get(*reinterpret_cast<ScriptArray*>(text->props + Builder::prop(text, "StrValue")->offset)) ==
          "stale");
    for (int i = 0; i < 15; ++i) world.ui().tick();
    CHECK(world.ui().focused() == nullptr);
    Builder::set_object(first, "FSCmdHandler", nullptr);
    CHECK(world.ui().open(first, false));
    world.ui().focus(first, true, true);
    CHECK(world.ui().invoke(first, "found", std::string("1")));
    dismiss();
    CHECK(Builder::get_int(event, "TriggerCount") == 1);
    CHECK(Builder::get_int(wrong, "TriggerCount") == 0);
    CHECK(str_get(*reinterpret_cast<ScriptArray*>(text->props + Builder::prop(text, "StrValue")->offset)).empty());
    for (int i = 0; i < 15; ++i) world.ui().tick();
    CHECK(world.ui().focused() == nullptr);
}

TEST(kismet_music_bank_randomized_slot_reuse) {
    std::mt19937 rng(7);
    auto pick = [&](int n) { return int(rng() % uint32_t(n)); };
    size_t hits = 0, lookups = 0;
    for (int round = 0; round < 300; ++round) {
        Property tracks, wrong, name, late;
        tracks.name = names().make("MusicTrackBank");
        tracks.pk = PropKind::Array;
        wrong.name = tracks.name;
        wrong.pk = PropKind::Int;
        name.name = names().make("VarName");
        name.pk = PropKind::Name;
        name.offset = 0;
        late.name = name.name;
        late.pk = PropKind::Name;
        late.offset = 8;
        Class cls[5];
        cls[0].own_props = {&tracks, &name};
        cls[1].own_props = {&name};
        cls[2].own_props = {&wrong, &name};
        cls[3].own_props = {&tracks};
        cls[4].own_props = {&tracks, &late};
        const Name pool[] = {names().make("A"), names().make("B"), names().make("C"), Name{}};
        struct Obj {
            Object o;
            Name n[4];
        };
        std::vector<std::unique_ptr<Obj>> own;
        std::vector<Object*> slots{nullptr};
        std::vector<uint32_t> free_ids;
        uint64_t rev = 1;
        FreedSlots freed;
        MusicBankIndex index;
        auto add = [&] {
            own.push_back(std::make_unique<Obj>());
            auto& b = *own.back();
            b.o.cls = pick(12) ? &cls[pick(3) ? 1 : pick(5)] : nullptr;
            for (auto& n : b.n)
                n = pool[pick(4)];
            b.o.props = pick(8) ? reinterpret_cast<uint8_t*>(b.n) : nullptr;
            if (free_ids.empty())
                slots.push_back(&b.o);
            else {
                slots[free_ids.back()] = &b.o;
                free_ids.pop_back();
            }
        };
        for (int step = 0; step < 60; ++step) {
            switch (pick(5)) {
            case 0:
                for (int n = pick(20); n-- > 0;)
                    add();
                ++rev;
                break; // link
            case 1:
                for (size_t i = 1; i < slots.size(); ++i) // unload
                    if (slots[i] && !pick(3)) {
                        slots[i] = nullptr;
                        free_ids.push_back(uint32_t(i));
                        freed.slots.push_back(uint32_t(i));
                    }
                if (!pick(8)) {  // forgotten before the index saw them
                    freed.first = freed.end();
                    freed.slots.clear();
                }
                ++rev;
                break;
            case 2:
                for (int n = pick(5); n-- > 0;)
                    add();
                ++rev;
                break; // detached relink
            case 3:
                if (!own.empty()) {
                    auto& b = *own[size_t(pick(int(own.size())))];
                    b.n[pick(4)] = pool[pick(4)];
                    if (!pick(3)) b.o.props = b.o.props ? nullptr : reinterpret_cast<uint8_t*>(b.n);
                }
                break;
            default:
                break;
            }
            if (pick(3)) continue; // several changes between lookups
            const Name wanted = pool[pick(3)];
            Object* expect = nullptr;
            for (auto* o : slots) {
                if (!o || !o->props || !o->cls) continue;
                auto* t = o->cls->find_prop(tracks.name);
                if (!t || t->pk != PropKind::Array) continue;
                auto* p = o->cls->find_prop(name.name);
                if (!p || p->pk != PropKind::Name) continue;
                Name v;
                std::memcpy(&v, o->props + p->offset, sizeof v);
                if (v == wanted) {
                    expect = o;
                    break;
                }
            }
            ++lookups;
            hits += expect != nullptr;
            CHECK(index.find(slots, rev, freed, wanted) == expect);
        }
        for (auto& b : own) {
            b->o.props = nullptr;
            b->o.cls = nullptr;
        }
    }
    CHECK(hits > 0);
    std::printf("    lookups %zu hits %zu\n", lookups, hits);
}
