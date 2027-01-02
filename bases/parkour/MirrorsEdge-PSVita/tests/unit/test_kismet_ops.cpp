// Standard Engine Kismet ops: SeqAct_Gate, SeqCond_CompareBool,
// SeqCond_CompareInt, SeqCond_Increment, SeqAct_ToggleGodMode,
// SeqAct_ChangeCollision, SeqAct_AttachToEvent, SeqEvent_Death,
// SeqEvent_Destroyed and SeqVar_External resolution. Hand-built objects over
// the game's own classes; the persistent London level only provides a
// WorldInfo. Without the user's unpacked packages every case prints SKIP and
// passes.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/kismet.h"
#include "core/natives_engine.h"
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

// One element of an op's InputLinks/OutputLinks/VariableLinks/EventLinks
// array, grown on demand, and a named member of it.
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

void output(Object* op, int index, const char* desc, Object* target = nullptr, int target_input = 0) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "OutputLinks", index, &s);
    if (!e) return;
    if (Property* d = member(s, "LinkDesc")) str_set(*reinterpret_cast<ScriptArray*>(e + d->offset), desc);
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

// An op's EventLinks entry (SeqAct_AttachToEvent) with its LinkedEvents.
void event_link(Object* op, int index, const char* desc, Object* ev) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "EventLinks", index, &s);
    if (!e) return;
    if (Property* d = member(s, "LinkDesc")) str_set(*reinterpret_cast<ScriptArray*>(e + d->offset), desc);
    Property* lp = member(s, "LinkedEvents");
    if (!lp) return;
    auto* events = reinterpret_cast<ScriptArray*>(e + lp->offset);
    array_resize(*events, 1, prop_element_stride(prop_inner(lp)));
    std::memcpy(events->data, &ev, sizeof ev);
}

// A VariableLinks entry on a Sequence itself: LinkVar names the external
// variable, LinkedVariables holds what the sequence connects it to.
void seq_variable(Object* seq, int index, const char* link_var, Object* var) {
    Struct* s = nullptr;
    uint8_t* e = link(seq, "VariableLinks", index, &s);
    if (!e) return;
    if (Property* lv = member(s, "LinkVar")) {
        Name n = names().make(link_var);
        std::memcpy(e + lv->offset, &n, sizeof n);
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

    bool load() {
        if (!data_available()) return false;
        for (const char* n : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                              "AliceGame", "Chapter1_L1_P"}) {
            std::string err;
            auto p = Package::load_file(std::string(kDataDir) + "/" + n + ".upk", &err);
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
        std::string err;
        ok = world->adopt_levels({"Chapter1_L1_P"}, &err) && world->world_info();
        return ok;
    }

    Object* make(const char* cls, Object* outer, const char* name) {
        Class* c = lk.find_class(cls);
        return c ? vm->new_object(c, outer, names().make(name)) : nullptr;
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

}  // namespace

// SeqAct_Gate: an open gate passes In, a closed one blocks it; Open/Close/
// Toggle set bOpen, and AutoCloseCount closes the gate after that many uses.
TEST(kismet_ops_gate_open_close_toggle_autoclose) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "GateSeq");
    Object* gate = f->make("Engine.SeqAct_Gate", seq, "Gate");
    Object* after = f->make("Engine.SeqAct_SetBool", seq, "After");
    Object* value = f->make("Engine.SeqVar_Bool", seq, "Value");
    CHECK(seq && gate && after && value);
    if (!seq || !gate || !after || !value) return;
    for (Object* o : {gate, after, value}) add_object(seq, "SequenceObjects", o);
    put(gate, "ParentSequence", seq);
    put(after, "ParentSequence", seq);
    put(value, "ParentSequence", seq);
    put_bool(after, "DefaultValue", true);
    input(gate, 0, "In");
    input(gate, 1, "Open");
    input(gate, 2, "Close");
    input(gate, 3, "Toggle");
    output(gate, 0, "Out", after, 0);
    input(after, 0, "In");
    variable(after, 0, "Target", value, true);
    put<int32_t>(gate, "AutoCloseCount", 2);
    put_bool(gate, "bOpen", false);  // start closed

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    const float dt = 1.f / 30.f;
    // Closed gate: In passes nothing (ActivateCount 1).
    CHECK(k.activate_input(gate, 0));
    CHECK(!output_impulse(gate, 0));
    k.tick(dt);
    // Open arms the auto-close threshold: ActivateCount 2 + AutoCloseCount 2.
    CHECK(k.activate_input(gate, 1));
    CHECK(get_bool(gate, "bOpen"));
    CHECK_EQ(get<int32_t>(gate, "CurrentCloseCount"), 4);
    k.tick(dt);
    // In passes while ActivateCount < CurrentCloseCount (3 < 4).
    CHECK(k.activate_input(gate, 0));
    CHECK(output_impulse(gate, 0));
    CHECK(get_bool(gate, "bOpen"));
    k.tick(dt);
    CHECK_EQ(get<int32_t>(value, "bValue"), 1);  // the Out link ran the SetBool
    // The second use reaches the threshold: it passes, then the gate closes.
    CHECK(k.activate_input(gate, 0));
    CHECK(output_impulse(gate, 0));
    CHECK(!get_bool(gate, "bOpen"));  // autocount exceeded
    k.tick(dt);
    // Now closed: In is blocked again.
    CHECK(k.activate_input(gate, 0));
    CHECK(!output_impulse(gate, 0));
    k.tick(dt);
    // Toggle opens, Toggle closes.
    CHECK(k.activate_input(gate, 3));
    CHECK(get_bool(gate, "bOpen"));
    k.tick(dt);
    CHECK(k.activate_input(gate, 3));
    CHECK(!get_bool(gate, "bOpen"));
    k.tick(dt);
    // Open then Close: In is blocked.
    CHECK(k.activate_input(gate, 1));
    CHECK(get_bool(gate, "bOpen"));
    k.tick(dt);
    CHECK(k.activate_input(gate, 2));
    CHECK(!get_bool(gate, "bOpen"));
    k.tick(dt);
    CHECK(k.activate_input(gate, 0));
    CHECK(!output_impulse(gate, 0));
}

// SeqCond_CompareBool: bResult is the AND of the linked "Bool" variables, the
// True/False output follows it and the writeable "Result" link receives it.
TEST(kismet_ops_compare_bool) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "CmpBoolSeq");
    Object* cond = f->make("Engine.SeqCond_CompareBool", seq, "Cmp");
    Object* b1 = f->make("Engine.SeqVar_Bool", seq, "B1");
    Object* b2 = f->make("Engine.SeqVar_Bool", seq, "B2");
    Object* result = f->make("Engine.SeqVar_Bool", seq, "Result");
    CHECK(seq && cond && b1 && b2 && result);
    if (!seq || !cond || !b1 || !b2 || !result) return;
    for (Object* o : {cond, b1, b2, result}) add_object(seq, "SequenceObjects", o);
    for (Object* o : {cond, b1, b2, result}) put(o, "ParentSequence", seq);
    input(cond, 0, "In");
    output(cond, 0, "True");
    output(cond, 1, "False");
    variable(cond, 0, "Bool", b1, false);
    variable(cond, 1, "Bool", b2, false);
    variable(cond, 2, "Result", result, true, "bResult");
    put<int32_t>(b1, "bValue", 1);
    put<int32_t>(b2, "bValue", 1);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(cond, 0));
    CHECK(output_impulse(cond, 0));
    CHECK(!output_impulse(cond, 1));
    CHECK_EQ(get<int32_t>(result, "bValue"), 1);
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);  // let the sequence go idle before changing the condition
    CHECK(!output_impulse(cond, 0));
    put<int32_t>(b2, "bValue", 0);
    CHECK(k.activate_input(cond, 0));
    CHECK(!output_impulse(cond, 0));
    CHECK(output_impulse(cond, 1));
    CHECK_EQ(get<int32_t>(result, "bValue"), 0);
    k.tick(1.f / 30.f);
    CHECK(!output_impulse(cond, 1));
}

// SeqCond_CompareInt: the "A"/"B" SeqVar_Int values drive the five outputs
// A<=B, A>B, A==B, A<B, A>=B.
TEST(kismet_ops_compare_int) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "CmpIntSeq");
    Object* cond = f->make("Engine.SeqCond_CompareInt", seq, "Cmp");
    Object* a = f->make("Engine.SeqVar_Int", seq, "A");
    Object* b = f->make("Engine.SeqVar_Int", seq, "B");
    CHECK(seq && cond && a && b);
    if (!seq || !cond || !a || !b) return;
    for (Object* o : {cond, a, b}) add_object(seq, "SequenceObjects", o);
    for (Object* o : {cond, a, b}) put(o, "ParentSequence", seq);
    input(cond, 0, "In");
    for (int i = 0; i < 5; ++i) output(cond, i, "Out");
    variable(cond, 0, "A", a, false, "ValueA");
    variable(cond, 1, "B", b, false, "ValueB");
    put<int32_t>(a, "IntValue", 2);
    put<int32_t>(b, "IntValue", 2);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(cond, 0));
    CHECK(output_impulse(cond, 0));   // A <= B
    CHECK(!output_impulse(cond, 1));  // A > B
    CHECK(output_impulse(cond, 2));   // A == B
    CHECK(!output_impulse(cond, 3));  // A < B
    CHECK(output_impulse(cond, 4));   // A >= B
    k.tick(1.f / 30.f);
    put<int32_t>(a, "IntValue", 1);
    CHECK(k.activate_input(cond, 0));
    CHECK(output_impulse(cond, 0));
    CHECK(!output_impulse(cond, 2));
    CHECK(output_impulse(cond, 3));
    CHECK(!output_impulse(cond, 4));  // 1 >= 2 is false
    k.tick(1.f / 30.f);
    put<int32_t>(a, "IntValue", 5);
    CHECK(k.activate_input(cond, 0));
    CHECK(!output_impulse(cond, 0));
    CHECK(output_impulse(cond, 1));
    CHECK(!output_impulse(cond, 3));
    CHECK(output_impulse(cond, 4));  // 5 >= 2
    k.tick(1.f / 30.f);
    // UE3 USeqVar_Int::PublishValue sums every Int var linked under "A":
    // a second "A" var with 10 makes A = 5 + 10 = 15.
    {
        Struct* s = nullptr;
        uint8_t* e = link(cond, "VariableLinks", 0, &s);
        CHECK(e != nullptr);
        if (e) {
            Object* a2 = f->make("Engine.SeqVar_Int", seq, "A2");
            put<int32_t>(a2, "IntValue", 10);
            add_object(seq, "SequenceObjects", a2);
            put(a2, "ParentSequence", seq);
            if (Property* lp = member(s, "LinkedVariables")) {
                auto* vars = reinterpret_cast<ScriptArray*>(e + lp->offset);
                const int32_t ves = prop_element_stride(prop_inner(lp));
                array_resize(*vars, 2, ves);
                std::memcpy(static_cast<uint8_t*>(vars->data) + size_t(ves), &a2, sizeof a2);
            }
            CHECK(k.activate_input(cond, 0));
            CHECK(output_impulse(cond, 1));   // 15 > 2
            CHECK(!output_impulse(cond, 0));  // 15 <= 2 is false
            CHECK(!output_impulse(cond, 2));
            k.tick(1.f / 30.f);
        }
    }
}

// SeqCond_Increment: ValueA grows by IncrementAmount per activation, is
// written back to the linked "A" variable and compared against B.
TEST(kismet_ops_increment_counter) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "IncSeq");
    Object* cond = f->make("Engine.SeqCond_Increment", seq, "Inc");
    Object* a = f->make("Engine.SeqVar_Int", seq, "A");
    Object* b = f->make("Engine.SeqVar_Int", seq, "B");
    CHECK(seq && cond && a && b);
    if (!seq || !cond || !a || !b) return;
    for (Object* o : {cond, a, b}) add_object(seq, "SequenceObjects", o);
    for (Object* o : {cond, a, b}) put(o, "ParentSequence", seq);
    input(cond, 0, "In");
    for (int i = 0; i < 5; ++i) output(cond, i, "Out");
    variable(cond, 0, "A", a, false, "ValueA");
    variable(cond, 1, "B", b, false, "ValueB");
    put<int32_t>(cond, "IncrementAmount", 1);
    put<int32_t>(a, "IntValue", 0);
    put<int32_t>(b, "IntValue", 2);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(cond, 0));
    CHECK_EQ(get<int32_t>(a, "IntValue"), 1);
    CHECK(output_impulse(cond, 0));   // 1 <= 2
    CHECK(output_impulse(cond, 3));   // 1 < 2
    CHECK(!output_impulse(cond, 2));  // not equal yet
    k.tick(1.f / 30.f);
    CHECK(k.activate_input(cond, 0));
    CHECK_EQ(get<int32_t>(a, "IntValue"), 2);
    CHECK(output_impulse(cond, 2));   // A == B now
    CHECK_EQ(get<int32_t>(cond, "ValueA"), 2);
    k.tick(1.f / 30.f);
    CHECK(k.activate_input(cond, 0));
    CHECK_EQ(get<int32_t>(a, "IntValue"), 3);
    CHECK(output_impulse(cond, 1));   // 3 > 2
    CHECK(!output_impulse(cond, 2));
}

// SeqAct_ToggleGodMode: Enable sets, Disable clears, Toggle flips the target's
// controller bGodMode; a pawn target resolves to its controller.
TEST(kismet_ops_toggle_god_mode) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "GodSeq");
    Object* op = f->make("Engine.SeqAct_ToggleGodMode", seq, "God");
    Object* pawn = f->make("Engine.Pawn", nullptr, "P");
    Object* controller = f->make("Engine.Controller", nullptr, "C");
    Object* target = f->make("Engine.SeqVar_Object", seq, "Target");
    CHECK(seq && op && pawn && controller && target);
    if (!seq || !op || !pawn || !controller || !target) return;
    for (Object* o : {op, target}) add_object(seq, "SequenceObjects", o);
    put(op, "ParentSequence", seq);
    put(target, "ParentSequence", seq);
    put(pawn, "Controller", controller);
    put(target, "ObjValue", pawn);
    input(op, 0, "Enable");
    input(op, 1, "Disable");
    input(op, 2, "Toggle");
    output(op, 0, "Out");
    variable(op, 0, "Target", target, false, "Targets");

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(!get_bool(controller, "bGodMode"));
    CHECK(k.activate_input(op, 0));
    CHECK(get_bool(controller, "bGodMode"));
    CHECK(k.activate_input(op, 2));
    CHECK(!get_bool(controller, "bGodMode"));
    CHECK(k.activate_input(op, 2));
    CHECK(get_bool(controller, "bGodMode"));
    CHECK(k.activate_input(op, 1));
    CHECK(!get_bool(controller, "bGodMode"));
}

// SeqAct_ChangeCollision: with a current ObjInstanceVersion the authored
// CollisionType drives the actor (AActor::OnChangeCollision ->
// SetCollisionType + SetCollisionFromCollisionType). The cooked ops carry
// flags false/false with CollisionType BlockAll=2, so flags are only the
// legacy path (CollisionType CustomDefault=0). The op's own CollisionType is
// never overwritten. NoCollision=1 clears both flags, the Block* family
// {2,3,6,8} sets both, the Touch* family {4,5,7} only collides.
TEST(kismet_ops_change_collision) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "CollSeq");
    Object* op = f->make("Engine.SeqAct_ChangeCollision", seq, "Coll");
    Object* actor = f->make("Engine.Trigger", nullptr, "T");
    Object* target = f->make("Engine.SeqVar_Object", seq, "Target");
    CHECK(seq && op && actor && target);
    if (!seq || !op || !actor || !target) return;
    for (Object* o : {op, target}) add_object(seq, "SequenceObjects", o);
    put(op, "ParentSequence", seq);
    put(target, "ParentSequence", seq);
    put(target, "ObjValue", actor);
    input(op, 0, "In");
    output(op, 0, "Out");
    variable(op, 0, "Target", target, false, "Targets");
    put_bool(op, "bBlockActors", false);
    put_bool(op, "bCollideActors", false);
    put<uint8_t>(op, "CollisionType", 2);  // COLLIDE_BlockAll, as cooked

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(op, 0));
    CHECK_EQ(int(get<uint8_t>(op, "CollisionType")), 2);  // op's own value untouched
    CHECK_EQ(int(get<uint8_t>(actor, "CollisionType")), 2);
    CHECK(get_bool(actor, "bCollideActors"));
    CHECK(get_bool(actor, "bBlockActors"));
    put<uint8_t>(op, "CollisionType", 1);  // COLLIDE_NoCollision
    CHECK(k.activate_input(op, 0));
    CHECK_EQ(int(get<uint8_t>(actor, "CollisionType")), 1);
    CHECK(!get_bool(actor, "bCollideActors"));
    CHECK(!get_bool(actor, "bBlockActors"));
    put<uint8_t>(op, "CollisionType", 4);  // COLLIDE_TouchAll
    CHECK(k.activate_input(op, 0));
    CHECK_EQ(int(get<uint8_t>(actor, "CollisionType")), 4);
    CHECK(get_bool(actor, "bCollideActors"));
    CHECK(!get_bool(actor, "bBlockActors"));
    // Legacy path: CollisionType CustomDefault=0 falls back to the flags.
    put<uint8_t>(op, "CollisionType", 0);
    put_bool(op, "bBlockActors", true);
    CHECK(k.activate_input(op, 0));
    CHECK_EQ(int(get<uint8_t>(actor, "CollisionType")), 2);
    CHECK(get_bool(actor, "bBlockActors"));
    put_bool(op, "bBlockActors", false);
    put_bool(op, "bCollideActors", true);
    CHECK(k.activate_input(op, 0));
    CHECK_EQ(int(get<uint8_t>(actor, "CollisionType")), 4);
    CHECK(get_bool(actor, "bCollideActors"));
    CHECK(!get_bool(actor, "bBlockActors"));
}

// SeqAct_AttachToEvent + SeqEvent_Death: attaching duplicates the event onto
// the attachee, and notify_death (APawn::Died's TriggerEventClass) fires the
// duplicate, which routes its output like the original.
TEST(kismet_ops_attach_to_event_and_death) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "AttachSeq");
    Object* attach = f->make("Engine.SeqAct_AttachToEvent", seq, "Attach");
    Object* death = f->make("Engine.SeqEvent_Death", seq, "Death");
    Object* after = f->make("Engine.SeqAct_SetBool", seq, "After");
    Object* value = f->make("Engine.SeqVar_Bool", seq, "Value");
    Object* pawn = f->make("Engine.Pawn", nullptr, "DeadPawn");
    Object* attachee = f->make("Engine.SeqVar_Object", seq, "Attachee");
    CHECK(seq && attach && death && after && value && pawn && attachee);
    if (!seq || !attach || !death || !after || !value || !pawn || !attachee) return;
    for (Object* o : {attach, death, after, value, attachee}) add_object(seq, "SequenceObjects", o);
    for (Object* o : {attach, death, after, value, attachee}) put(o, "ParentSequence", seq);
    put(attachee, "ObjValue", pawn);
    input(attach, 0, "In");
    output(attach, 0, "Out");
    variable(attach, 0, "Attachee", attachee, false);
    event_link(attach, 0, "Event", death);
    put_bool(after, "DefaultValue", true);
    input(after, 0, "In");
    output(death, 0, "Out", after, 0);
    variable(after, 0, "Target", value, true);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    const size_t events_before = k.events().size();
    CHECK(k.activate_input(attach, 0));
    CHECK_EQ(k.events().size(), events_before + 1);  // the duplicate registered
    // The duplicate is in the pawn's GeneratedEvents and carries the links.
    bool in_generated = false;
    if (Property* ge = prop(pawn, "GeneratedEvents"); ge && ge->pk == PropKind::Array) {
        auto* arr = reinterpret_cast<ScriptArray*>(pawn->props + ge->offset);
        Property* inner = prop_inner(ge);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
            Object* ev = nullptr;
            std::memcpy(&ev, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof ev);
            if (ev && ev->cls && ev->cls->path() == "Engine.SeqEvent_Death") in_generated = true;
        }
    }
    CHECK(in_generated);
    // Death of the pawn fires the duplicate; its output reaches the SetBool.
    CHECK_EQ(k.notify_death(pawn, nullptr), 1);  // only the duplicate (originator = pawn)
    k.tick(1.f / 30.f);
    CHECK_EQ(get<int32_t>(value, "bValue"), 1);
    // The duplicate carries the CDO's MaxTriggerCount=1: a second death does
    // not fire it again.
    CHECK_EQ(k.notify_death(pawn, nullptr), 0);
}

// SeqAct_AttachToEvent unload: duplicates must own their property buffers
// (deep copy, not memcpy aliases), so growing the source event's
// DuplicateEvts (realloc) and unloading the level cannot double-free or
// dangle. Two distinct attachees plus a duplicate attachee entry: the dup
// attachee is processed once (AddUniqueItem), DuplicateEvts grows to 2.
TEST(kismet_ops_attach_to_event_unload) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "AttachUnloadSeq");
    Object* attach = f->make("Engine.SeqAct_AttachToEvent", seq, "Attach");
    Object* death = f->make("Engine.SeqEvent_Death", seq, "Death");
    Object* after = f->make("Engine.SeqAct_SetBool", seq, "After");
    Object* pawn_a = f->make("Engine.Pawn", nullptr, "PawnA");
    Object* pawn_b = f->make("Engine.Pawn", nullptr, "PawnB");
    Object* att_a = f->make("Engine.SeqVar_Object", seq, "AttA");
    Object* att_a2 = f->make("Engine.SeqVar_Object", seq, "AttA2");
    Object* att_b = f->make("Engine.SeqVar_Object", seq, "AttB");
    CHECK(seq && attach && death && after && pawn_a && pawn_b && att_a && att_a2 && att_b);
    if (!seq || !attach || !death || !after || !pawn_a || !pawn_b || !att_a || !att_a2 || !att_b)
        return;
    for (Object* o : {after, attach, death, att_a, att_a2, att_b})
        add_object(seq, "SequenceObjects", o);
    for (Object* o : {attach, death, after, att_a, att_a2, att_b}) put(o, "ParentSequence", seq);
    put(att_a, "ObjValue", pawn_a);
    put(att_a2, "ObjValue", pawn_a);  // duplicate attachee: processed once
    put(att_b, "ObjValue", pawn_b);
    input(attach, 0, "In");
    output(attach, 0, "Out");
    variable(attach, 0, "Attachee", att_a, false);
    variable(attach, 1, "Attachee", att_a2, false);
    variable(attach, 2, "Attachee", att_b, false);
    event_link(attach, 0, "Event", death);
    input(after, 0, "In");
    output(death, 0, "Out", after, 0);
    output(after, 0, "Out", attach, 0);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    const size_t events_before = k.events().size();
    // Dispatch the attach from the sequence scan. Registering its duplicates
    // grows the scanned object list while the original pass is in progress.
    CHECK(k.activate_output_link(after, 0));
    k.tick(1.f / 30.f);
    CHECK_EQ(k.events().size(), events_before + 2);  // two duplicates, not three
    // The source event's DuplicateEvts grew to 2 (a realloc of that array).
    int32_t dup_count = 0;
    if (Property* de = prop(death, "DuplicateEvts"); de && de->pk == PropKind::Array) {
        auto* arr = reinterpret_cast<ScriptArray*>(death->props + de->offset);
        dup_count = arr->num;
    }
    CHECK_EQ(dup_count, 2);
    // Each duplicate owns its OutputLinks buffer: it must not alias the
    // source event's array (the memcpy bug double-freed it on unload).
    void* src_links = nullptr;
    if (Property* ol = prop(death, "OutputLinks"); ol && ol->pk == PropKind::Array) {
        auto* arr = reinterpret_cast<ScriptArray*>(death->props + ol->offset);
        src_links = arr->data;
    }
    CHECK(src_links != nullptr);
    if (Property* de = prop(death, "DuplicateEvts"); de && de->pk == PropKind::Array) {
        auto* arr = reinterpret_cast<ScriptArray*>(death->props + de->offset);
        Property* inner = prop_inner(de);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
            Object* dup = nullptr;
            std::memcpy(&dup, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof dup);
            CHECK(dup && dup->cls);
            if (!dup || !dup->cls) continue;
            void* dup_links = nullptr;
            if (Property* ol = prop(dup, "OutputLinks"); ol && ol->pk == PropKind::Array) {
                auto* darr = reinterpret_cast<ScriptArray*>(dup->props + ol->offset);
                dup_links = darr->data;
            }
            CHECK(dup_links != nullptr);
            CHECK(dup_links != src_links);
        }
    }
    // Unload the level: with aliased buffers this double-freed; with deep
    // copies it runs clean. The fixture/world teardown then frees both the
    // source event and the duplicates exactly once each.
    k.remove_level({seq});
}

// SeqEvent_Destroyed: World::destroy fires the actor's registered
// SeqEvent_Destroyed (retail AActor::Destroyed).
TEST(kismet_ops_destroyed_event) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "DestroyedSeq");
    Object* ev = f->make("Engine.SeqEvent_Destroyed", seq, "Destroyed");
    Object* after = f->make("Engine.SeqAct_SetBool", seq, "After");
    Object* value = f->make("Engine.SeqVar_Bool", seq, "Value");
    Object* actor = f->make("Engine.Pawn", nullptr, "Doomed");
    CHECK(seq && ev && after && value && actor);
    if (!seq || !ev || !after || !value || !actor) return;
    for (Object* o : {ev, after, value}) add_object(seq, "SequenceObjects", o);
    for (Object* o : {ev, after, value}) put(o, "ParentSequence", seq);
    put(ev, "Originator", actor);
    output(ev, 0, "Out", after, 0);
    put_bool(after, "DefaultValue", true);
    input(after, 0, "In");
    variable(after, 0, "Target", value, true);

    // The world's own instance, so World::destroy's Kismet hook is installed.
    register_kismet_natives(*f->vm, *f->world);
    Kismet* k = f->world->kismet();
    CHECK(k != nullptr);
    if (!k) return;
    CHECK(k->adopt_sequence(seq, nullptr));
    CHECK(f->world->destroy(actor));  // AActor::Destroyed fires SeqEvent_Destroyed
    CHECK(output_impulse(ev, 0));
    k->tick(1.f / 30.f);
    CHECK_EQ(get<int32_t>(value, "bValue"), 1);
}

// SeqVar_External: a link to an external variable redirects through the
// parent sequence's VariableLinks (LinkVar == the external's name), so an op
// wired to the external writes the real variable.
TEST(kismet_ops_external_variable_resolution) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "ExtSeq");
    Object* setbool = f->make("Engine.SeqAct_SetBool", seq, "Set");
    Object* ext = f->make("Engine.SeqVar_External", seq, "ExtTarget");
    Object* real = f->make("Engine.SeqVar_Bool", seq, "RealTarget");
    CHECK(seq && setbool && ext && real);
    if (!seq || !setbool || !ext || !real) return;
    for (Object* o : {setbool, ext, real}) add_object(seq, "SequenceObjects", o);
    for (Object* o : {setbool, ext, real}) put(o, "ParentSequence", seq);
    put_bool(setbool, "DefaultValue", true);
    input(setbool, 0, "In");
    output(setbool, 0, "Out");
    variable(setbool, 0, "Target", ext, true);  // the op links the external
    seq_variable(seq, 0, "ExtTarget", real);     // the sequence connects it

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(setbool, 0));
    CHECK_EQ(get<int32_t>(real, "bValue"), 1);  // the real var got the write
    CHECK_EQ(get<int32_t>(ext, "bValue"), 0);   // the external itself untouched
}

// Retail ability Activated continues along Out when there is no compatible
// local controller. The live-grant matrix and history separation run against
// the actual spawned Alice in the W2 package fixture.
TEST(kismet_w2_ability_out_without_local_controller) {
    Fixture* f = ready();
    if (!f) return;
    CHECK(f->world->local_player() == nullptr);
    auto* seq = f->make("Engine.Sequence", nullptr, "AbilitySeq");
    auto* action = f->make("AliceGame.SeqAct_AliceAbilityControl", seq, "Ability");
    auto* next = f->make("Engine.SeqAct_SetBool", seq, "AbilityOut");
    auto* value = f->make("Engine.SeqVar_Bool", seq, "AbilityOutValue");
    CHECK(seq && action && next && value);
    if (!seq || !action || !next || !value) return;
    for (auto* o : {action, next, value}) {
        add_object(seq, "SequenceObjects", o);
        put(o, "ParentSequence", seq);
    }
    input(action, 0, "Add");
    input(action, 1, "Remove");
    output(action, 0, "Out", next);
    input(next, 0, "In");
    variable(next, 0, "Target", value, true);
    put_bool(next, "DefaultValue", true);
    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    for (uint8_t ability : {4, 5, 6, 7, 8}) {
        put<uint8_t>(action, "AbilityToControl", ability);
        put<int32_t>(value, "bValue", 0);
        CHECK(k.activate_input(action, 0));
        CHECK(output_impulse(action, 0));
        k.tick(1.f / 30.f);
        CHECK_EQ(get<int32_t>(value, "bValue"), 1);
    }
}

// TV-0052 T01–T04: the slide graph starts fading on activation. Only
// Finished sends the immediate cinematic input and the delayed teleport.
TEST(kismet_tv0052_camera_fade_schedule) {
    Fixture* f = ready();
    if (!f) return;
    auto* seq = f->make("Engine.Sequence", nullptr, "FadeSchedule");
    auto* fade = f->make("Engine.SeqAct_CameraFade", seq, "FadeToBlack");
    auto* out = f->make("Engine.SeqAct_SetBool", seq, "FadeOutPin");
    auto* cinema = f->make("Engine.SeqAct_SetBool", seq, "CinemaEnablePin");
    auto* teleport = f->make("Engine.SeqAct_SetBool", seq, "DelayedTeleportPin");
    CHECK(seq && fade && out && cinema && teleport);
    if (!seq || !fade || !out || !cinema || !teleport) return;
    for (auto* op : {fade, out, cinema, teleport}) {
        add_object(seq, "SequenceObjects", op);
        put(op, "ParentSequence", seq);
        input(op, 0, "In");
    }
    output(fade, 0, "Out", out);
    output(fade, 1, "Finished", cinema);
    Struct* output_struct = nullptr;
    auto* link_entry = link(fade, "OutputLinks", 1, &output_struct);
    auto* links_prop = member(output_struct, "Links");
    auto* inner = prop_inner(links_prop);
    auto* links_type = prop_struct_type(inner);
    auto* links = reinterpret_cast<ScriptArray*>(link_entry + links_prop->offset);
    const int stride = prop_element_stride(inner);
    array_resize(*links, 2, stride);
    auto* second = static_cast<uint8_t*>(links->data) + stride;
    auto* linked_op = member(links_type, "LinkedOp");
    std::memcpy(second + linked_op->offset, &teleport, sizeof teleport);
    Struct* input_struct = nullptr;
    auto* delayed_input = link(teleport, "InputLinks", 0, &input_struct);
    const float delay = 0.1f;
    std::memcpy(delayed_input + member(input_struct, "ActivateDelay")->offset, &delay, sizeof delay);

    for (float elapsed : {0.f, 0.999f, 1.f, 1.01f}) {
        Kismet k(f->lk, *f->vm, *f->world);
        CHECK(k.adopt_sequence(seq, nullptr));
        for (auto* op : {out, cinema, teleport}) put<int32_t>(op, "ActivateCount", 0);
        put(fade, "FadeTime", 1.f);
        put(fade, "FadeOpacity", 1.f);
        put_bool(fade, "bLatentExecution", true);
        CHECK(k.activate_input(fade, 0));
        CHECK(output_impulse(fade, 0));
        CHECK(!output_impulse(fade, 1));
        k.tick(elapsed);
        CHECK_EQ(get<int32_t>(out, "ActivateCount"), 1);
        CHECK_EQ(output_impulse(fade, 1), elapsed >= 1.f);
        CHECK_EQ(get<int32_t>(cinema, "ActivateCount"), 0);
        if (elapsed < 1.f) {
            k.tick(1.001f - elapsed);
            CHECK(output_impulse(fade, 1));
        }
        k.tick(0.f);
        CHECK_EQ(get<int32_t>(cinema, "ActivateCount"), 1);
        CHECK_EQ(get<int32_t>(teleport, "ActivateCount"), 0);
        k.tick(0.099f);
        CHECK_EQ(get<int32_t>(teleport, "ActivateCount"), 0);
        k.tick(0.002f);
        CHECK_EQ(get<int32_t>(teleport, "ActivateCount"), 1);
        CHECK_EQ(get<int32_t>(cinema, "ActivateCount"), 1);
    }

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    put_bool(fade, "bLatentExecution", true);
    auto* disabled = member(output_struct, "bDisabled");
    CHECK(disabled);
    if (disabled) bool_set(disabled, link_entry + disabled->offset, true);
    CHECK(k.activate_input(fade, 0));
    k.tick(1.f);
    CHECK(!get_bool(fade, "bActive"));
    CHECK(!output_impulse(fade, 1));
}

// TV-0052 C01–C03 all use BlockAll, including on an InterpActor whose
// collision component is not a brush. Hiding that actor is independent.
TEST(kismet_tv0052_set_collision_type_channels) {
    Fixture* f = ready();
    if (!f) return;
    auto* actor = f->make("Engine.InterpActor", nullptr, "HiddenKeyholeDoor");
    auto* component = f->make("Engine.StaticMeshComponent", actor, "DoorMesh");
    CHECK(actor && component);
    if (!actor || !component) return;
    put(actor, "CollisionComponent", component);
    put_bool(actor, "bHidden", true);
    auto& w = *f->world;
    auto change = [&](uint8_t type) {
        CHECK(w.event_parms(actor, "SetCollisionType", [&](Function* fn, uint8_t* parms) {
            auto* p = member(fn, "NewCollisionType");
            CHECK(p);
            if (p) parms[p->offset] = type;
        }, {}, true));
    };
    for (uint8_t type : {uint8_t(1), uint8_t(2), uint8_t(6), uint8_t(2)}) {
        change(type);
        CHECK_EQ(int(get<uint8_t>(actor, "CollisionType")), int(type));
        CHECK_EQ(int(get<uint8_t>(actor, "ReplicatedCollisionType")), int(type));
        CHECK(get_bool(actor, "bHidden"));
        CHECK_EQ(get_bool(actor, "bCollideActors"), type != 1);
        CHECK_EQ(get_bool(actor, "bBlockActors"), type != 1);
        CHECK_EQ(get_bool(actor, "BlockRigidBody"), type != 1);
        CHECK_EQ(get_bool(component, "CollideActors"), type != 1);
        CHECK_EQ(get_bool(component, "BlockRigidBody"), type != 1);
        if (type != 1) {
            CHECK(get_bool(component, "BlockNonZeroExtent"));
            CHECK_EQ(get_bool(component, "BlockZeroExtent"), type == 2);
        }
    }
}

TEST(kismet_tv0052_fade_preserves_camera_until_zero_opacity) {
    Fixture* f = ready();
    if (!f) return;
    auto* seq = f->make("Engine.Sequence", nullptr, "CameraFadeState");
    auto* fade = f->make("Engine.SeqAct_CameraFade", seq, "FadeState");
    auto* target = f->make("Engine.SeqVar_Object", seq, "FadePlayer");
    auto* pc = f->make("Engine.PlayerController", nullptr, "FadePlayerController");
    auto* camera = f->make("Engine.Camera", pc, "FadeCamera");
    CHECK(seq && fade && target && pc && camera);
    if (!seq || !fade || !target || !pc || !camera) return;
    for (auto* op : {fade, target}) {
        add_object(seq, "SequenceObjects", op);
        put(op, "ParentSequence", seq);
    }
    input(fade, 0, "In");
    output(fade, 0, "Out");
    output(fade, 1, "Finished");
    variable(fade, 0, "Target", target, false, "Targets");
    put(target, "ObjValue", pc);
    put(pc, "PlayerCamera", camera);
    put(camera, "FadeAmount", 0.25f);
    put(fade, "FadeTime", 1.f);
    put(fade, "FadeOpacity", 1.f);
    put_bool(fade, "bPersistFade", true);
    put_bool(fade, "bLatentExecution", true);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(fade, 0));
    CHECK(get_bool(camera, "bEnableFading"));
    const auto alpha = get<std::array<float, 2>>(camera, "FadeAlpha");
    CHECK_EQ(alpha[0], 0.25f);
    CHECK_EQ(alpha[1], 1.f);
    CHECK_EQ(get<float>(camera, "FadeTimeRemaining"), 1.f);
    k.tick(1.f);
    CHECK(get_bool(camera, "bEnableFading"));

    put(fade, "FadeOpacity", 0.f);
    CHECK(k.activate_input(fade, 0));
    k.tick(1.f);
    CHECK(!get_bool(camera, "bEnableFading"));
    // The retail client event clears the enable flag without writing
    // FadeAmount. Camera.UpdateCamera owns the interpolated value.
    const auto clear = get<std::array<float, 2>>(camera, "FadeAlpha");
    CHECK_EQ(clear[1], 0.f);
}
