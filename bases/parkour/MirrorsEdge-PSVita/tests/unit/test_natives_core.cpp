// Unit tests for the Core.Object natives added for the game's bytecode
// (docs/CORE_NATIVES.md). A synthetic package declares each native with its
// game parameter list; Vm::call then invokes it through a parameter buffer,
// the same path a native event call takes. GetFuncName is additionally reached
// from assembled bytecode so its caller frame is exercised.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "core/linker.h"
#include "core/vm.h"
#include "pkg_builder.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

struct Asm {
    PkgBuilder& b;
    Bytes code;
    int32_t mem = 0;
    explicit Asm(PkgBuilder& pb) : b(pb) {}
    Asm& t(uint8_t v) { code.u8(v); mem += 1; return *this; }
    Asm& obj(int32_t idx) { code.i32(idx); mem += 8; return *this; }
    Asm& inst(int32_t p) { return t(EX_InstanceVariable).obj(p); }
    Asm& byte_int(uint8_t v) { return t(EX_IntConstByte).t(v); }
};

constexpr uint64_t PARM = CPF_Parm;
constexpr uint64_t OPT = CPF_Parm | CPF_OptionalParm;
constexpr uint64_t OUT = CPF_Parm | CPF_OutParm;
constexpr uint64_t RET = CPF_Parm | CPF_OutParm | CPF_ReturnParm;

struct Spec {
    int32_t cls;
    uint64_t flags;
    int32_t ref = 0;
    int32_t dim = 1;
};

struct Quat {
    float x, y, z, w;
};

struct Fixture {
    PkgBuilder b;
    int32_t core, cls_class, fn_class, state_class, struct_class, enum_class;
    int32_t intp, floatp, boolp, namep, strp, objp, classp, structp, ifacep, arrp;
    int32_t object, thing;
    int32_t vec, rot, quat, mat, ea;
    int32_t counter = 0;   // Thing.Counter

    Fixture() {
        core = b.import("Core", "Package", 0, "Core");
        cls_class = b.import("Core", "Class", core, "Class");
        fn_class = b.import("Core", "Class", core, "Function");
        fn_class = b.import("Core", "Class", core, "Function");
        state_class = b.import("Core", "Class", core, "State");
        struct_class = b.import("Core", "Class", core, "ScriptStruct");
        enum_class = b.import("Core", "Class", core, "Enum");
        intp = b.import("Core", "Class", core, "IntProperty");
        floatp = b.import("Core", "Class", core, "FloatProperty");
        boolp = b.import("Core", "Class", core, "BoolProperty");
        namep = b.import("Core", "Class", core, "NameProperty");
        strp = b.import("Core", "Class", core, "StrProperty");
        objp = b.import("Core", "Class", core, "ObjectProperty");
        classp = b.import("Core", "Class", core, "ClassProperty");
        structp = b.import("Core", "Class", core, "StructProperty");
        ifacep = b.import("Core", "Class", core, "InterfaceProperty");
        arrp = b.import("Core", "Class", core, "ArrayProperty");

        vec = make_struct("Vector", {{floatp, 0}, {floatp, 0}, {floatp, 0}});
        rot = make_struct("Rotator", {{intp, 0}, {intp, 0}, {intp, 0}});
        quat = make_struct("Quat", {{floatp, 0}, {floatp, 0}, {floatp, 0}, {floatp, 0}});
        mat = make_struct("Matrix", {{floatp, 0, 0, 16}});

        ea = b.add_export(enum_class, 0, 0, "EA");
        {
            Bytes& c = b.body(ea);
            field_head(c);
            c.i32(0).i32(0).i32(3);
            b.put_name(c, "EA_One");
            b.put_name(c, "EA_Two");
            b.put_name(c, "EA_Three");
        }

        object = b.add_export(cls_class, 0, 0, "Object");
        thing = b.add_export(cls_class, 0, 0, "Thing");
        build_natives();
    }

    void field_head(Bytes& c) {
        c.i32(0);                    // NetIndex
        b.put_name(c, "None");       // tagged property terminator
    }
    // Property body, including the references its property class stores.
    void prop_body(int32_t p, int32_t next, uint64_t flags, int32_t ref = 0, int32_t dim = 1,
                   int refs = 0) {
        Bytes& c = b.body(p);
        field_head(c);
        c.i32(0);            // SuperField
        c.i32(next);         // Next
        c.i32(dim);          // ArrayDim
        c.u64(flags);
        if (refs >= 1) c.i32(ref);
        if (refs >= 2) c.i32(0);
    }
    int ref_slots(int32_t p) const {
        if (p == classp) return 2;
        if (p == objp || p == structp || p == arrp || p == ifacep) return 1;
        return 0;
    }
    void struct_body(int32_t ex, int32_t children) {
        Bytes& c = b.body(ex);
        field_head(c);       // NetIndex + Name None
        c.i32(0);            // SuperField
        c.i32(0);            // Next
        c.i32(children);
        c.i32(0).i32(0);     // script sizes
        c.u32(0);            // StructFlags
        b.put_name(c, "None");  // tagged defaults terminator
    }
    int32_t make_struct(const std::string& name, std::vector<Spec> fields) {
        int32_t ex = b.add_export(struct_class, 0, 0, name);
        std::vector<int32_t> ps;
        for (size_t i = 0; i < fields.size(); ++i)
            ps.push_back(b.add_export(fields[i].cls, 0, ex, "F" + std::to_string(i)));
        for (size_t i = 0; i < fields.size(); ++i)
            prop_body(ps[i], i + 1 < fields.size() ? ps[i + 1] : 0, 0, 0, fields[i].dim,
                      ref_slots(fields[i].cls));
        struct_body(ex, ps.empty() ? 0 : ps[0]);
        return ex;
    }
    void func_body(int32_t fn, int32_t children, Asm* code, uint32_t flags, uint16_t inative,
                   int32_t next = 0) {
        Bytes& c = b.body(fn);
        field_head(c);       // NetIndex + Name None
        c.i32(0);            // SuperField
        c.i32(next);
        c.i32(children);
        if (code) c.i32(code->mem).i32(int32_t(code->code.size())).raw(code->code);
        else c.i32(0).i32(0);
        c.u16(inative).u8(0).u32(flags);
    }
    int32_t add_fn(const std::string& name, const std::vector<Spec>& specs,
                   uint32_t flags = FUNC_Native | FUNC_Final, uint16_t inative = 0,
                   Asm* code = nullptr, int32_t outer = 0) {
        if (!outer) outer = object;
        int32_t fn = b.add_export(fn_class, 0, outer, name);
        std::vector<int32_t> ps;
        std::vector<int32_t> refs;
        for (size_t i = 0; i < specs.size(); ++i) {
            int32_t ref = specs[i].ref;
            int32_t p = b.add_export(specs[i].cls, 0, fn, "P" + std::to_string(i));
            if (specs[i].cls == arrp && ref == 0) {
                ref = b.add_export(strp, 0, p, "Inner");
                prop_body(ref, 0, 0);
            }
            ps.push_back(p);
            refs.push_back(ref);
        }
        for (size_t i = 0; i < specs.size(); ++i)
            prop_body(ps[i], i + 1 < specs.size() ? ps[i + 1] : 0, specs[i].flags, refs[i],
                      specs[i].dim, ref_slots(specs[i].cls));
        func_body(fn, ps.empty() ? 0 : ps[0], code, flags, inative);
        return fn;
    }
    void class_body(int32_t cls, int32_t super, int32_t children) {
        Bytes& c = b.body(cls);
        c.i32(0).i32(super).i32(0).i32(children).i32(0).i32(0);
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);
        c.u32(0).i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        b.put_name(c, "None");
        c.i32(0);
    }
    void state_body(int32_t st, int32_t next, int32_t children) {
        Bytes& c = b.body(st);
        field_head(c);
        c.i32(0);            // SuperField
        c.i32(next);
        c.i32(children);
        c.i32(0).i32(0);
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);
    }
    int32_t event_fn(const std::string& name, int32_t state, int value) {
        Asm s(b);
        s.t(EX_Let).inst(counter).byte_int(uint8_t(value));
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        return add_fn(name, {}, FUNC_Defined | FUNC_Event, 0, &s, state);
    }
    void build_natives();
};

struct TestWorld {
    Fixture x;
    Linker lk;
    Vm vm{lk};
    Class* thing = nullptr;
    Object* self = nullptr;
    TestWorld() {
        lk.add_package(Package::load("NCore", x.b.build(), nullptr));
        lk.link();
        vm.register_core_natives("NCore.Object");
        thing = lk.find_class("NCore.Thing");
        if (thing) self = vm.new_object(thing, nullptr, names().make("Thing0"));
    }
};

struct Inv {
    Function* fn = nullptr;
    std::vector<uint8_t> buf;

    Inv() = default;
    Inv(Inv&& other) noexcept : fn(std::exchange(other.fn, nullptr)), buf(std::move(other.buf)) {}
    ~Inv() { if (fn) struct_destroy(fn, buf.data()); }
};

Inv make(TestWorld& w, const char* name) {
    Inv c;
    c.fn = w.thing ? w.lk.find_function(w.thing, names().make(name)) : nullptr;
    if (!c.fn) {
        std::fprintf(stderr, "    no native %s\n", name);
        ++g_failures;
        c.buf.resize(16);
    } else {
        c.buf.assign(size_t(std::max(c.fn->props_size, 16)), 0);
    }
    return c;
}

void run(TestWorld& w, Inv& c) {
    try {
        w.vm.call(w.self, c.fn, c.buf.data());
    } catch (const VmError& e) {
        std::printf("    VmError: %s\n", e.message.c_str());
        ++g_failures;
    }
}

uint8_t* at(Inv& c, size_t i) { return c.buf.data() + c.fn->own_props[i]->offset; }
uint8_t* ret(Inv& c) { return c.buf.data() + c.fn->return_prop->offset; }

void set_i(Inv& c, size_t i, int32_t v) { std::memcpy(at(c, i), &v, 4); }
void set_f(Inv& c, size_t i, float v) { std::memcpy(at(c, i), &v, 4); }
void set_b(Inv& c, size_t i, bool v) { uint32_t u = v ? 1u : 0u; std::memcpy(at(c, i), &u, 4); }
void set_n(Inv& c, size_t i, const char* v) { Name n = names().make(v); std::memcpy(at(c, i), &n, 8); }
void set_s(Inv& c, size_t i, const char* v) { str_set(*reinterpret_cast<ScriptArray*>(at(c, i)), v); }
void set_obj(Inv& c, size_t i, Object* o) { std::memcpy(at(c, i), &o, sizeof o); }
void set_vec(Inv& c, size_t i, Vec3 v) { std::memcpy(at(c, i), &v, sizeof v); }
void set_rot(Inv& c, size_t i, Rot3 v) { std::memcpy(at(c, i), &v, sizeof v); }
void set_quat(Inv& c, size_t i, Quat q) { std::memcpy(at(c, i), &q, sizeof q); }
void set_mat(Inv& c, size_t i, const float* m) { std::memcpy(at(c, i), m, 64); }
void set_iface(Inv& c, size_t i, Object* o, void* iface) {
    ScriptInterface si;
    si.object = o;
    si.iface = iface;
    std::memcpy(at(c, i), &si, sizeof si);
}

int32_t get_i(Inv& c) { int32_t v; std::memcpy(&v, ret(c), 4); return v; }
float get_f(Inv& c) { float v; std::memcpy(&v, ret(c), 4); return v; }
bool get_b(Inv& c) { uint32_t v; std::memcpy(&v, ret(c), 4); return v != 0; }
Name get_n(Inv& c) { Name v; std::memcpy(&v, ret(c), 8); return v; }
std::string get_s(Inv& c) {
    auto* a = reinterpret_cast<ScriptArray*>(ret(c));
    std::string s = str_get(*a);
    array_free(*a);
    return s;
}
Object* get_o(Inv& c) { Object* v; std::memcpy(&v, ret(c), sizeof v); return v; }
Vec3 get_vec(Inv& c) { Vec3 v; std::memcpy(&v, ret(c), sizeof v); return v; }
Rot3 get_rot(Inv& c) { Rot3 v; std::memcpy(&v, ret(c), sizeof v); return v; }
void get_mat(Inv& c, float* out) { std::memcpy(out, ret(c), 64); }

bool log_has(TestWorld& w, const std::string& text) {
    for (const auto& l : w.vm.log())
        if (l.find(text) != std::string::npos) return true;
    return false;
}

bool near(float a, float b, float tol = 1e-4f) { return std::fabs(a - b) <= tol; }

int32_t counter_of(TestWorld& w) {
    Property* p = w.thing->find_prop(names().make("Counter"));
    int32_t v = -1;
    if (p && w.self->props) std::memcpy(&v, w.self->props + p->offset, 4);
    return v;
}

void Fixture::build_natives() {
    using S = std::vector<Spec>;

    add_fn("Divide_IntInt", {{intp, PARM}, {intp, PARM}, {intp, RET}});
    add_fn("Divide_FloatFloat", {{floatp, PARM}, {floatp, PARM}, {floatp, RET}});
    add_fn("VSize2D", {{structp, PARM, vec}, {floatp, RET}});
    add_fn("VSizeSq2D", {{structp, PARM, vec}, {floatp, RET}});
    add_fn("Acos", {{floatp, PARM}, {floatp, RET}});
    add_fn("Atan2", {{floatp, PARM}, {floatp, PARM}, {floatp, RET}});
    add_fn("Normalize", {{structp, PARM, rot}, {structp, RET, rot}});
    add_fn("NormalizeRotAxis", {{intp, PARM}, {intp, RET}});
    add_fn("VLerp", {{structp, PARM, vec}, {structp, PARM, vec}, {floatp, PARM},
                     {structp, RET, vec}});
    add_fn("RLerp", {{structp, PARM, rot}, {structp, PARM, rot}, {floatp, PARM},
                     {boolp, OPT}, {structp, RET, rot}});
    add_fn("FInterpTo", {{floatp, PARM}, {floatp, PARM}, {floatp, PARM}, {floatp, PARM},
                         {floatp, RET}});
    add_fn("FInterpEaseInOut", {{floatp, PARM}, {floatp, PARM}, {floatp, PARM},
                                {floatp, PARM}, {floatp, RET}});
    add_fn("FCubicInterp", {{floatp, PARM}, {floatp, PARM}, {floatp, PARM}, {floatp, PARM},
                            {floatp, PARM}, {floatp, RET}});
    add_fn("RInterpTo", {{structp, PARM, rot}, {structp, PARM, rot}, {floatp, PARM},
                         {floatp, PARM}, {boolp, OPT}, {structp, RET, rot}});
    add_fn("QuatToRotator", {{structp, PARM, quat}, {structp, RET, rot}});
    add_fn("QuatRotateVector", {{structp, PARM, quat}, {structp, PARM, vec},
                                {structp, RET, vec}});
    add_fn("MakeRotationMatrix", {{structp, PARM, rot}, {structp, RET, mat}});
    add_fn("MakeRotationTranslationMatrix", {{structp, PARM, vec}, {structp, PARM, rot},
                                             {structp, RET, mat}});
    add_fn("Multiply_MatrixMatrix", {{structp, PARM, mat}, {structp, PARM, mat},
                                     {structp, RET, mat}});
    add_fn("TransformVector", {{structp, PARM, mat}, {structp, PARM, vec},
                               {structp, RET, vec}});
    add_fn("TransformVectorByRotation", {{structp, PARM, rot}, {structp, PARM, vec},
                                         {boolp, OPT}, {structp, RET, vec}});
    add_fn("PointDistToLine", {{structp, PARM, vec}, {structp, PARM, vec},
                               {structp, PARM, vec}, {structp, OUT, vec}, {floatp, RET}});
    add_fn("GetFuncName", {{namep, RET}}, FUNC_Native | FUNC_Final, 200);
    add_fn("PathName", {{objp, PARM}, {strp, RET}});
    add_fn("GetEnum", {{objp, PARM}, {intp, PARM}, {namep, RET}});
    add_fn("ToHex", {{intp, PARM}, {strp, RET}});
    add_fn("ParseStringIntoArray", {{strp, PARM}, {arrp, OUT}, {strp, PARM}, {boolp, PARM}});
    add_fn("DynamicLoadObject", {{strp, PARM}, {classp, PARM}, {boolp, OPT}, {objp, RET}});
    add_fn("FindObject", {{strp, PARM}, {classp, PARM}, {objp, RET}});
    add_fn("Localize", {{strp, PARM}, {strp, PARM}, {strp, PARM}, {strp, RET}});
    add_fn("SaveConfig", {});
    add_fn("StaticSaveConfig", {});
    add_fn("ScriptTrace", {});
    add_fn("IsPendingKill", {{boolp, RET}});
    add_fn("IsUTracing", {{boolp, RET}});
    add_fn("SetUTracing", {{boolp, PARM}});
    add_fn("EqualEqual_InterfaceInterface", {{ifacep, PARM}, {ifacep, PARM}, {boolp, RET}});
    add_fn("NotEqual_InterfaceInterface", {{ifacep, PARM}, {ifacep, PARM}, {boolp, RET}});
    add_fn("PushState", {{namep, PARM}, {namep, OPT}});
    add_fn("PopState", {{boolp, OPT}});
    add_fn("DumpStateStack", {});
    add_fn("IsInState", {{namep, PARM}, {boolp, OPT}, {boolp, RET}});

    counter = b.add_export(intp, 0, thing, "Counter");

    // AskName(): return GetFuncName();   GetFuncName's index in this package is
    // 200, so the assembled call token reaches it.
    {
        Asm s(b);
        s.t(EX_Return).t(200).t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        add_fn("AskName", {{namep, RET}}, FUNC_Defined, 0, &s, thing);
    }

    // Two states; every event records progress in Counter.
    int32_t first = b.add_export(state_class, 0, thing, "First");
    event_fn("PausedState", first, 10);
    event_fn("PushedState", first, 11);
    event_fn("PoppedState", first, 12);
    event_fn("ContinuedState", first, 13);

    int32_t second = b.add_export(state_class, 0, thing, "Second");
    event_fn("PausedState", second, 20);
    event_fn("PushedState", second, 21);
    event_fn("PoppedState", second, 22);
    event_fn("ContinuedState", second, 23);
    int32_t third = b.add_export(state_class, 0, thing, "Third");
    event_fn("PausedState", third, 30);
    event_fn("PushedState", third, 31);
    event_fn("PoppedState", third, 32);
    event_fn("ContinuedState", third, 33);
    state_body(first, second, 0);
    state_body(second, third, 0);
    state_body(third, 0, 0);

    // Class field chain: Counter -> First -> Second.
    prop_body(counter, first, 0, 0, 1, 0);
    class_body(thing, object, counter);
    // Object's fields are found through each function's outer; no chain needed.
    class_body(object, 0, 0);
}

const State* current_state(TestWorld& w) { return w.vm.state_of(w.self).state; }

}  // namespace

TEST(nc_world_links) {
    TestWorld w;
    CHECK(w.thing != nullptr);
    CHECK(w.self != nullptr);
    CHECK_EQ(w.lk.stats().fields_failed, 0);
    CHECK_EQ(w.lk.stats().scripts_failed, 0);
    CHECK(w.lk.find_function(w.thing, names().make("Acos")) != nullptr);
}

TEST(nc_divide_preserves_warnings_and_signed_zero) {
    TestWorld w;
    Inv i = make(w, "Divide_IntInt");
    set_i(i, 0, -11);
    set_i(i, 1, 0);
    run(w, i);
    CHECK_EQ(get_i(i), 0);
    CHECK(log_has(w, "Divide by zero"));
    Inv f = make(w, "Divide_FloatFloat");
    set_f(f, 0, 1.f);
    set_f(f, 1, -0.f);
    const auto warnings = w.vm.log().size();
    run(w, f);
    CHECK(std::isinf(get_f(f)) && std::signbit(get_f(f)));
    CHECK_EQ(w.vm.log().size(), warnings + 1);
    set_f(f, 0, 0.f);
    run(w, f);
    CHECK(std::isnan(get_f(f)));
}

TEST(nc_vsize2d) {
    TestWorld w;
    Inv c = make(w, "VSize2D");
    set_vec(c, 0, {3.f, 4.f, 99.f});
    run(w, c);
    CHECK_NEAR(get_f(c), 5.f, 1e-4);
    Inv z = make(w, "VSize2D");
    set_vec(z, 0, {0.f, 0.f, 7.f});
    run(w, z);
    CHECK_NEAR(get_f(z), 0.f, 1e-6);
}

TEST(nc_vsizesq2d) {
    TestWorld w;
    Inv c = make(w, "VSizeSq2D");
    set_vec(c, 0, {3.f, 4.f, 99.f});
    run(w, c);
    CHECK_NEAR(get_f(c), 25.f, 1e-4);
}

TEST(nc_acos) {
    TestWorld w;
    Inv c = make(w, "Acos");
    set_f(c, 0, 0.f);
    run(w, c);
    CHECK_NEAR(get_f(c), 1.5707963f, 1e-5);
    Inv hi = make(w, "Acos");
    set_f(hi, 0, 2.f);
    run(w, hi);
    CHECK_NEAR(get_f(hi), 0.f, 1e-5);
    Inv lo = make(w, "Acos");
    set_f(lo, 0, -2.f);
    run(w, lo);
    CHECK_NEAR(get_f(lo), 3.14159265f, 1e-5);
}

TEST(nc_atan2) {
    TestWorld w;
    Inv c = make(w, "Atan2");
    set_f(c, 0, 1.f);
    set_f(c, 1, 1.f);
    run(w, c);
    CHECK_NEAR(get_f(c), 0.78539816f, 1e-5);
    Inv z = make(w, "Atan2");
    set_f(z, 0, 0.f);
    set_f(z, 1, 0.f);
    run(w, z);
    CHECK_NEAR(get_f(z), 0.f, 1e-6);
}

TEST(nc_normalize) {
    TestWorld w;
    Inv c = make(w, "Normalize");
    set_rot(c, 0, {40000, -40000, 70000});
    run(w, c);
    Rot3 r = get_rot(c);
    CHECK_EQ(r.pitch, -25536);
    CHECK_EQ(r.yaw, 25536);
    CHECK_EQ(r.roll, 4464);
}

TEST(nc_normalize_rot_axis) {
    TestWorld w;
    int32_t cases[4][2] = {{40000, -25536}, {-40000, 25536}, {32767, 32767}, {32768, -32768}};
    for (auto& k : cases) {
        Inv c = make(w, "NormalizeRotAxis");
        set_i(c, 0, k[0]);
        run(w, c);
        CHECK_EQ(get_i(c), k[1]);
    }
}

TEST(nc_vlerp) {
    TestWorld w;
    Inv c = make(w, "VLerp");
    set_vec(c, 0, {0.f, 10.f, 20.f});
    set_vec(c, 1, {10.f, 20.f, 30.f});
    set_f(c, 2, 0.5f);
    run(w, c);
    Vec3 v = get_vec(c);
    CHECK_NEAR(v.x, 5.f, 1e-5);
    CHECK_NEAR(v.y, 15.f, 1e-5);
    CHECK_NEAR(v.z, 25.f, 1e-5);
}

TEST(nc_rlerp) {
    TestWorld w;
    Inv c = make(w, "RLerp");
    set_rot(c, 0, {0, 0, 0});
    set_rot(c, 1, {3, 200, 300});
    set_f(c, 2, 0.5f);
    set_b(c, 3, false);
    run(w, c);
    Rot3 r = get_rot(c);
    CHECK_EQ(r.pitch, 1);   // trunc(1.5)
    CHECK_EQ(r.yaw, 100);
    CHECK_EQ(r.roll, 150);
    // Shortest path wraps the delta, but the result is not wrapped again.
    Inv s = make(w, "RLerp");
    set_rot(s, 0, {60000, 0, 0});
    set_rot(s, 1, {1000, 0, 0});
    set_f(s, 2, 1.f);
    set_b(s, 3, true);
    run(w, s);
    CHECK_EQ(get_rot(s).pitch, 66536);
}

TEST(nc_finterp_to) {
    TestWorld w;
    auto value = [&](float cur, float target, float dt, float speed) {
        Inv c = make(w, "FInterpTo");
        set_f(c, 0, cur);
        set_f(c, 1, target);
        set_f(c, 2, dt);
        set_f(c, 3, speed);
        run(w, c);
        return get_f(c);
    };
    CHECK_NEAR(value(0.f, 10.f, 1.f, 0.25f), 2.5f, 1e-5);
    CHECK_NEAR(value(0.f, 10.f, 0.f, 0.25f), 0.f, 1e-6);
    CHECK_NEAR(value(0.f, 10.f, 10.f, 5.f), 10.f, 1e-5);
    CHECK_NEAR(value(0.f, 10.f, 1.f, -1.f), 0.f, 1e-6);
}

TEST(nc_finterp_ease_in_out) {
    TestWorld w;
    auto value = [&](float a, float b, float alpha, float exp) {
        Inv c = make(w, "FInterpEaseInOut");
        set_f(c, 0, a);
        set_f(c, 1, b);
        set_f(c, 2, alpha);
        set_f(c, 3, exp);
        run(w, c);
        return get_f(c);
    };
    CHECK_NEAR(value(0.f, 10.f, 0.5f, 2.f), 5.f, 1e-5);
    CHECK_NEAR(value(0.f, 10.f, 0.25f, 2.f), 1.25f, 1e-5);
    CHECK_NEAR(value(0.f, 10.f, 0.75f, 2.f), 8.75f, 1e-5);
}

TEST(nc_fcubic_interp) {
    TestWorld w;
    auto value = [&](float a) {
        Inv c = make(w, "FCubicInterp");
        set_f(c, 0, 2.f);
        set_f(c, 1, 1.f);
        set_f(c, 2, 8.f);
        set_f(c, 3, -1.f);
        set_f(c, 4, a);
        run(w, c);
        return get_f(c);
    };
    CHECK_NEAR(value(0.f), 2.f, 1e-5);
    CHECK_NEAR(value(1.f), 8.f, 1e-5);
    CHECK_NEAR(value(0.5f), 5.25f, 1e-5);
}

TEST(nc_rinterp_to) {
    TestWorld w;
    auto value = [&](int32_t cur, int32_t target, float dt, float speed, bool constant) {
        Inv c = make(w, "RInterpTo");
        set_rot(c, 0, {cur, 0, 0});
        set_rot(c, 1, {target, 0, 0});
        set_f(c, 2, dt);
        set_f(c, 3, speed);
        set_b(c, 4, constant);
        run(w, c);
        return get_rot(c).pitch;
    };
    CHECK_EQ(value(0, 1000, 1.f, 1.f, false), 1000);
    CHECK_EQ(value(0, 1000, 1.f, 0.5f, false), 500);
    CHECK_EQ(value(0, 1000, 1.f, 100.f, true), 100);
    CHECK_EQ(value(0, -1000, 1.f, 100.f, true), -100);
    CHECK_EQ(value(500, 500, 1.f, 1.f, false), 500);
    CHECK_EQ(value(0, 1000, 1.f, 0.f, false), 1000);
    CHECK_EQ(value(0, 1000, 0.f, 1.f, false), 0);
    // Alpha truncates to zero: the engine returns Target, not Current.
    CHECK_EQ(value(0, 1000, 0.0004f, 1.f, false), 1000);
    // Delta wraps across the rotator seam.
    CHECK_EQ(value(60000, 1000, 1.f, 1.f, false), 1000);
}

TEST(nc_quat_to_rotator) {
    TestWorld w;
    Inv c = make(w, "QuatToRotator");
    set_quat(c, 0, {0.f, 0.f, 0.f, 1.f});
    run(w, c);
    Rot3 r = get_rot(c);
    CHECK_EQ(r.pitch, 0);
    CHECK_EQ(r.yaw, 0);
    CHECK_EQ(r.roll, 0);
    Inv y = make(w, "QuatToRotator");
    const float h = 0.70710678f;
    set_quat(y, 0, {0.f, 0.f, h, h});
    run(w, y);
    CHECK_NEAR(float(get_rot(y).yaw), 16384.f, 1.f);
    CHECK_EQ(get_rot(y).pitch, 0);
    CHECK_EQ(get_rot(y).roll, 0);
}

TEST(nc_quat_rotate_vector) {
    TestWorld w;
    Inv c = make(w, "QuatRotateVector");
    set_quat(c, 0, {0.f, 0.f, 0.f, 1.f});
    set_vec(c, 1, {1.f, 2.f, 3.f});
    run(w, c);
    Vec3 v = get_vec(c);
    CHECK_NEAR(v.x, 1.f, 1e-5);
    CHECK_NEAR(v.y, 2.f, 1e-5);
    CHECK_NEAR(v.z, 3.f, 1e-5);
    Inv h = make(w, "QuatRotateVector");
    set_quat(h, 0, {0.f, 0.f, 1.f, 0.f});
    set_vec(h, 1, {1.f, 0.f, 0.f});
    run(w, h);
    Vec3 r = get_vec(h);
    CHECK_NEAR(r.x, -1.f, 1e-5);
    CHECK_NEAR(r.y, 0.f, 1e-5);
    CHECK_NEAR(r.z, 0.f, 1e-5);
}

TEST(nc_make_rotation_matrix) {
    TestWorld w;
    Inv c = make(w, "MakeRotationMatrix");
    set_rot(c, 0, {0, 16384, 0});
    run(w, c);
    float m[16];
    get_mat(c, m);
    const float want[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (int i = 0; i < 16; ++i) CHECK_NEAR(m[i], want[i], 1e-5);
}

TEST(nc_make_rotation_translation_matrix) {
    TestWorld w;
    Inv c = make(w, "MakeRotationTranslationMatrix");
    set_vec(c, 0, {1.f, 2.f, 3.f});
    set_rot(c, 1, {0, 0, 0});
    run(w, c);
    float m[16];
    get_mat(c, m);
    CHECK_NEAR(m[0], 1.f, 1e-6);
    CHECK_NEAR(m[5], 1.f, 1e-6);
    CHECK_NEAR(m[10], 1.f, 1e-6);
    CHECK_NEAR(m[15], 1.f, 1e-6);
    CHECK_NEAR(m[12], 1.f, 1e-6);
    CHECK_NEAR(m[13], 2.f, 1e-6);
    CHECK_NEAR(m[14], 3.f, 1e-6);
}

TEST(nc_multiply_matrix_matrix) {
    TestWorld w;
    const float yaw90[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    Inv c = make(w, "Multiply_MatrixMatrix");
    set_mat(c, 0, yaw90);
    set_mat(c, 1, yaw90);
    run(w, c);
    float m[16];
    get_mat(c, m);
    const float yaw180[16] = {-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (int i = 0; i < 16; ++i) CHECK_NEAR(m[i], yaw180[i], 1e-5);
}

TEST(nc_transform_vector) {
    TestWorld w;
    // Rotation yaw 90 with translation (10,0,0).
    const float m[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 10, 0, 0, 1};
    Inv c = make(w, "TransformVector");
    set_mat(c, 0, m);
    set_vec(c, 1, {1.f, 0.f, 0.f});
    run(w, c);
    Vec3 v = get_vec(c);
    CHECK_NEAR(v.x, 10.f, 1e-5);
    CHECK_NEAR(v.y, 1.f, 1e-5);
    CHECK_NEAR(v.z, 0.f, 1e-5);
}

TEST(nc_transform_vector_by_rotation) {
    TestWorld w;
    for (int inv = 0; inv < 2; ++inv) {
        Inv c = make(w, "TransformVectorByRotation");
        set_rot(c, 0, {0, 16384, 0});
        set_vec(c, 1, {1.f, 0.f, 0.f});
        set_b(c, 2, inv != 0);
        run(w, c);
        Vec3 v = get_vec(c);
        CHECK_NEAR(v.x, 0.f, 1e-5);
        CHECK_NEAR(v.y, inv ? -1.f : 1.f, 1e-5);
        CHECK_NEAR(v.z, 0.f, 1e-5);
    }
}

TEST(nc_point_dist_to_line) {
    TestWorld w;
    Inv c = make(w, "PointDistToLine");
    set_vec(c, 0, {1.f, 1.f, 0.f});
    set_vec(c, 1, {1.f, 0.f, 0.f});
    set_vec(c, 2, {0.f, 0.f, 0.f});
    run(w, c);
    CHECK_NEAR(get_f(c), 1.f, 1e-5);
    Vec3 close;
    std::memcpy(&close, at(c, 3), sizeof close);
    CHECK_NEAR(close.x, 1.f, 1e-5);
    CHECK_NEAR(close.y, 0.f, 1e-5);
    // Zero-length line: the closest point is the origin.
    Inv z = make(w, "PointDistToLine");
    set_vec(z, 0, {3.f, 4.f, 0.f});
    set_vec(z, 1, {0.f, 0.f, 0.f});
    set_vec(z, 2, {0.f, 0.f, 0.f});
    run(w, z);
    CHECK_NEAR(get_f(z), 5.f, 1e-5);
    std::memcpy(&close, at(z, 3), sizeof close);
    CHECK_NEAR(close.x, 0.f, 1e-6);
    CHECK_NEAR(close.y, 0.f, 1e-6);
}

TEST(nc_get_func_name) {
    TestWorld w;
    // Called directly the caller frame is the native itself.
    Inv c = make(w, "GetFuncName");
    run(w, c);
    CHECK(names().str(get_n(c)) == "GetFuncName");
    // Called from script it names the calling function.
    Function* ask = w.lk.find_function(w.thing, names().make("AskName"));
    CHECK(ask != nullptr);
    if (ask) {
        std::vector<uint8_t> parms(size_t(std::max(ask->props_size, 16)), 0);
        try {
            w.vm.call(w.self, ask, parms.data());
        } catch (const VmError& e) {
            std::printf("    VmError: %s\n", e.message.c_str());
            ++g_failures;
        }
        Name n;
        std::memcpy(&n, parms.data() + ask->return_prop->offset, 8);
        CHECK(names().str(n) == "AskName");
    }
}

TEST(nc_path_name) {
    TestWorld w;
    Inv c = make(w, "PathName");
    set_obj(c, 0, w.self);
    run(w, c);
    std::string pn = get_s(c);
    CHECK(pn == "Thing0");
    Inv none = make(w, "PathName");
    set_obj(none, 0, nullptr);
    run(w, none);
    CHECK(get_s(none) == "None");
}

TEST(nc_get_enum) {
    TestWorld w;
    Enum* e = w.lk.find("NCore.EA") && w.lk.find("NCore.EA")->kind == ObjKind::Enum
                  ? static_cast<Enum*>(w.lk.find("NCore.EA")) : nullptr;
    CHECK(e != nullptr);
    Inv c = make(w, "GetEnum");
    set_obj(c, 0, e);
    set_i(c, 1, 1);
    run(w, c);
    CHECK(names().str(get_n(c)) == "EA_Two");
    Inv bad = make(w, "GetEnum");
    set_obj(bad, 0, e);
    set_i(bad, 1, 9);
    run(w, bad);
    CHECK(names().str(get_n(bad)) == "None");
    Inv nul = make(w, "GetEnum");
    set_obj(nul, 0, nullptr);
    set_i(nul, 1, 0);
    run(w, nul);
    CHECK(names().str(get_n(nul)) == "None");
}

TEST(nc_to_hex) {
    TestWorld w;
    Inv c = make(w, "ToHex");
    set_i(c, 0, 0x1a2b);
    run(w, c);
    CHECK(get_s(c) == "00001A2B");
    Inv neg = make(w, "ToHex");
    set_i(neg, 0, -1);
    run(w, neg);
    CHECK(get_s(neg) == "FFFFFFFF");
}

TEST(nc_parse_string_into_array) {
    TestWorld w;
    auto parse = [&](const char* base, const char* delim, bool cull) {
        Inv c = make(w, "ParseStringIntoArray");
        set_s(c, 0, base);
        set_s(c, 2, delim);
        set_b(c, 3, cull);
        run(w, c);
        auto* arr = reinterpret_cast<ScriptArray*>(at(c, 1));
        std::vector<std::string> out;
        for (int32_t i = 0; i < arr->num; ++i)
            out.push_back(str_get(*reinterpret_cast<ScriptArray*>(
                static_cast<uint8_t*>(arr->data) + size_t(i) * sizeof(ScriptArray))));
        for (int32_t i = 0; i < arr->num; ++i)
            array_free(*reinterpret_cast<ScriptArray*>(
                static_cast<uint8_t*>(arr->data) + size_t(i) * sizeof(ScriptArray)));
        array_free(*arr);
        return out;
    };
    auto all = parse("a,b,,c,", ",", false);
    CHECK_EQ(all.size(), size_t(5));
    CHECK(all.size() == 5 && all[0] == "a");
    CHECK(all.size() == 5 && all[2] == "");
    CHECK(all.size() == 5 && all[4] == "");
    // Culling removes trailing empties only.
    auto culled = parse("a,b,,c,", ",", true);
    CHECK_EQ(culled.size(), size_t(4));
    CHECK(culled.size() == 4 && culled[2] == "");
    // No delimiter given: split on spaces.
    auto spaces = parse("one two  three", "", false);
    CHECK_EQ(spaces.size(), size_t(4));
    CHECK(spaces.size() == 4 && spaces[1] == "two");
    CHECK(spaces.size() == 4 && spaces[2] == "");
    auto empty = parse("", " ", true);
    CHECK_EQ(empty.size(), size_t(0));
}

TEST(nc_dynamic_load_object) {
    TestWorld w;
    Class* fn_cls = w.lk.find("Core.Function") && w.lk.find("Core.Function")->kind == ObjKind::Class
                        ? static_cast<Class*>(w.lk.find("Core.Function")) : nullptr;
    CHECK(fn_cls != nullptr);
    Object* acos = w.lk.find("NCore.Object.Acos");
    CHECK(acos != nullptr);
    Inv c = make(w, "DynamicLoadObject");
    set_s(c, 0, "NCore.Object.Acos");
    set_obj(c, 1, fn_cls);
    set_b(c, 2, false);
    run(w, c);
    CHECK(get_o(c) == acos);
    CHECK(log_has(w, "DynamicLoadObject(NCore.Object.Acos"));
    // Class mismatch.
    Inv bad = make(w, "DynamicLoadObject");
    set_s(bad, 0, "NCore.Object.Acos");
    set_obj(bad, 1, w.thing);
    set_b(bad, 2, true);
    run(w, bad);
    CHECK(get_o(bad) == nullptr);
    // Missing path.
    Inv miss = make(w, "DynamicLoadObject");
    set_s(miss, 0, "NCore.DoesNotExist");
    set_obj(miss, 1, nullptr);
    set_b(miss, 2, false);
    run(w, miss);
    CHECK(get_o(miss) == nullptr);
    CHECK(log_has(w, "NCore.DoesNotExist"));
}

TEST(nc_find_object) {
    TestWorld w;
    Inv c = make(w, "FindObject");
    set_s(c, 0, "NCore.Thing");
    set_obj(c, 1, nullptr);
    run(w, c);
    CHECK(w.lk.find("NCore.Thing") != nullptr);
    CHECK(get_o(c) == w.lk.find("NCore.Thing"));
    Inv miss = make(w, "FindObject");
    set_s(miss, 0, "NCore.Missing");
    set_obj(miss, 1, nullptr);
    run(w, miss);
    CHECK(get_o(miss) == nullptr);
    CHECK(log_has(w, "FindObject(NCore.Missing) -> None"));
}

TEST(nc_localize) {
    TestWorld w;
    Inv c = make(w, "Localize");
    set_s(c, 0, "Section");
    set_s(c, 1, "Key");
    set_s(c, 2, "Package");
    run(w, c);
    CHECK(get_s(c).empty());  // no file, no text (010e41d0)
}

TEST(nc_disabled_engine_natives_log) {
    TestWorld w;
    for (const char* name : {"SaveConfig", "StaticSaveConfig", "ScriptTrace", "SetUTracing",
                             "IsUTracing"}) {
        Inv c = make(w, name);
        if (c.fn && c.fn->own_props.size() > 0 && (c.fn->own_props[0]->prop_flags & CPF_Parm) &&
            !(c.fn->own_props[0]->prop_flags & CPF_ReturnParm))
            set_b(c, 0, true);
        run(w, c);
    }
    CHECK(log_has(w, "SaveConfig(Thing0)"));
    CHECK(log_has(w, "StaticSaveConfig(NCore.Thing)"));
    CHECK(log_has(w, "ScriptTrace(Thing0)"));
    CHECK(log_has(w, "UTracing is disabled"));
}

TEST(nc_is_pending_kill) {
    TestWorld w;
    Inv c = make(w, "IsPendingKill");
    run(w, c);
    CHECK(!get_b(c));
    w.self->flags |= 0x0000000002000000ull;
    Inv k = make(w, "IsPendingKill");
    run(w, k);
    CHECK(get_b(k));
    w.self->flags = 0;
}

TEST(nc_interface_compare) {
    TestWorld w;
    Object* a = w.self;
    Object* b = w.thing;
    int dummy1 = 1, dummy2 = 2;
    auto eq = [&](Object* oa, void* ia, Object* ob, void* ib) {
        Inv c = make(w, "EqualEqual_InterfaceInterface");
        set_iface(c, 0, oa, ia);
        set_iface(c, 1, ob, ib);
        run(w, c);
        return get_b(c);
    };
    CHECK(eq(a, &dummy1, a, &dummy2));   // same object: interface ignored
    CHECK(!eq(a, &dummy1, b, &dummy1));
    CHECK(eq(nullptr, &dummy1, nullptr, &dummy1));   // both None: interface compared
    CHECK(!eq(nullptr, &dummy1, nullptr, &dummy2));
    CHECK(!eq(a, &dummy1, nullptr, &dummy1));
    Inv c = make(w, "NotEqual_InterfaceInterface");
    set_iface(c, 0, a, &dummy1);
    set_iface(c, 1, b, &dummy1);
    run(w, c);
    CHECK(get_b(c));
}

TEST(nc_push_pop_state) {
    TestWorld w;
    w.vm.goto_state(w.self, names().make("First"), Name{}, false, false);
    CHECK(current_state(w) != nullptr);
    // PushState('Second'): First.PausedState then Second.PushedState.
    Inv push = make(w, "PushState");
    set_n(push, 0, "Second");
    run(w, push);
    CHECK(current_state(w) != nullptr);
    CHECK(current_state(w) && names().str(current_state(w)->name) == "Second");
    CHECK_EQ(counter_of(w), 21);
    CHECK_EQ(w.vm.state_of(w.self).stack.size(), size_t(1));
    // Pushing the same state again is refused.
    Inv dup = make(w, "PushState");
    set_n(dup, 0, "Second");
    run(w, dup);
    CHECK_EQ(w.vm.state_of(w.self).stack.size(), size_t(1));
    CHECK(log_has(w, "already on the state stack"));
    // IsInState(bTestStateStack).
    auto in_state = [&](const char* n, bool stack) {
        Inv c = make(w, "IsInState");
        set_n(c, 0, n);
        set_b(c, 1, stack);
        run(w, c);
        return get_b(c);
    };
    CHECK(!in_state("First", false));
    CHECK(in_state("First", true));
    CHECK(in_state("Second", false));
    // DumpStateStack reports the stack.
    Inv dump = make(w, "DumpStateStack");
    run(w, dump);
    CHECK(log_has(w, "DumpStateStack(Thing0) current state: Second"));
    // A retail package may have interned "FIRST" before this fixture.
    const Name first = names().make("First");
    CHECK(log_has(w, "0 - " + names().str(first)));
    // PopState(): Second.PoppedState then First.ContinuedState.
    Inv pop = make(w, "PopState");
    set_b(pop, 0, false);
    run(w, pop);
    CHECK(current_state(w) && current_state(w)->name == first);
    CHECK_EQ(counter_of(w), 13);
    CHECK(w.vm.state_of(w.self).stack.empty());
    // PopState(true) unwinds every level.
    for (const char* s : {"Second", "Third"}) {
        Inv p = make(w, "PushState");
        set_n(p, 0, s);
        run(w, p);
    }
    CHECK_EQ(w.vm.state_of(w.self).stack.size(), size_t(2));
    Inv all = make(w, "PopState");
    set_b(all, 0, true);
    run(w, all);
    CHECK(w.vm.state_of(w.self).stack.empty());
    CHECK(current_state(w) && current_state(w)->name == first);
    CHECK_EQ(counter_of(w), 13);
    // PopState on an empty stack only logs.
    size_t before = w.vm.log().size();
    Inv none = make(w, "PopState");
    set_b(none, 0, false);
    run(w, none);
    CHECK(w.vm.log().size() > before);
    CHECK(log_has(w, "PopState without a valid state stack"));
}
