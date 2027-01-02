// VM tests on a synthetic package whose bytecode is assembled by hand in the
// shapes the UE3 compiler emits. Jump targets are memory-layout offsets, so
// the assembler tracks the memory size (object refs are 8 bytes in memory,
// 4 on disk).
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/linker.h"
#include "core/me_runtime.h"
#include "core/natives_engine.h"
#include "core/props.h"
#include "core/vm.h"
#include "core/vm_decoded.h"
#include "core/world.h"
#include "pkg_builder.h"
#include "suite_fixture.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

// The random numbers of the scripts go on from one case to the next: every case of the program starts with the same ones.
static const EachCase same_numbers([] { core_natives_seed(0x12345678u); });

namespace {

struct Asm {
    PkgBuilder& b;
    Bytes code;
    int32_t mem = 0;
    explicit Asm(PkgBuilder& pb) : b(pb) {}
    Asm& t(uint8_t v) { code.u8(v); mem += 1; return *this; }
    Asm& obj(int32_t idx) { code.i32(idx); mem += 8; return *this; }
    Asm& name(const std::string& n) { b.put_name(code, n); mem += 8; return *this; }
    Asm& u16(uint16_t v) { code.u16(v); mem += 2; return *this; }
    Asm& i32(int32_t v) { code.i32(v); mem += 4; return *this; }
    size_t hole() { size_t at = code.size(); u16(0); return at; }
    void patch(size_t at, int32_t v) { code.b[at] = uint8_t(v >> 8); code.b[at + 1] = uint8_t(v); }
    Asm& str(const std::string& s) {
        t(EX_StringConst);
        for (char c : s) t(uint8_t(c));
        return t(0);
    }
    Asm& local(int32_t p) { return t(EX_LocalVariable).obj(p); }
    Asm& inst(int32_t p) { return t(EX_InstanceVariable).obj(p); }
    Asm& byte_int(uint8_t v) { return t(EX_IntConstByte).t(v); }
};

struct Fixture {
    PkgBuilder b;
    int32_t core, cls_class, fn_class, state_class, intp, strp, boolp, namep, arrp;
    int32_t object;  // TCore.Object

    Fixture() {
        core = b.import("Core", "Package", 0, "Core");
        fn_class = b.import("Core", "Class", core, "Function");
        state_class = b.import("Core", "Class", core, "State");
        intp = b.import("Core", "Class", core, "IntProperty");
        strp = b.import("Core", "Class", core, "StrProperty");
        boolp = b.import("Core", "Class", core, "BoolProperty");
        namep = b.import("Core", "Class", core, "NameProperty");
        arrp = b.import("Core", "Class", core, "ArrayProperty");
        object = b.add_export(0, 0, 0, "Object");
    }

    // Property body: NetIndex, None, SuperField, Next, ArrayDim, flags, [refs]
    void prop_body(int32_t p, int32_t next, uint64_t flags, int32_t ref = 0, bool has_ref = false) {
        Bytes& c = b.body(p);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(next).i32(1).u64(flags);
        if (has_ref) c.i32(ref);
    }
    // Function body with optional bytecode.
    void func_body(int32_t fn, int32_t children, Asm* code, uint32_t flags, uint16_t inative = 0,
                   int32_t next = 0) {
        Bytes& c = b.body(fn);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(next).i32(children);
        if (code) {
            c.i32(code->mem).i32(int32_t(code->code.size())).raw(code->code);
        } else {
            c.i32(0).i32(0);
        }
        c.u16(inative).u8(0).u32(flags);
    }
    // Native operator with params of the given property classes.
    int32_t native(const std::string& name, uint16_t idx, std::vector<std::pair<int32_t, uint64_t>> parms,
                   int32_t outer, int32_t next = 0) {
        int32_t fn = b.add_export(fn_class, 0, outer, name);
        std::vector<int32_t> ps;
        for (size_t i = 0; i < parms.size(); ++i)
            ps.push_back(b.add_export(parms[i].first, 0, fn, "P" + std::to_string(i)));
        for (size_t i = 0; i < parms.size(); ++i)
            prop_body(ps[i], i + 1 < parms.size() ? ps[i + 1] : 0, parms[i].second);
        func_body(fn, ps.empty() ? 0 : ps[0], nullptr, FUNC_Native | FUNC_Final | FUNC_Operator, idx, next);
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
};

constexpr uint64_t PARM = CPF_Parm, OUT = CPF_Parm | CPF_OutParm, RET = CPF_Parm | CPF_OutParm | CPF_ReturnParm;

struct TestWorld {
    Linker lk;
    Vm vm{lk};
    Class* thing = nullptr;
    Object* self = nullptr;
    explicit TestWorld(std::vector<uint8_t> bytes) {
        lk.add_package(Package::load("TCore", std::move(bytes), nullptr));
        lk.link();
        for (const auto& e : lk.errors())
            if (e.find("unresolved import") == std::string::npos) std::printf("    linker: %s\n", e.c_str());
        vm.register_core_natives("TCore.Object");
        thing = lk.find_class("TCore.Thing");
        if (thing) self = vm.new_object(thing, nullptr, names().make("Thing0"));
    }
    Function* fn(const char* n) { return thing ? lk.find_function(thing, names().make(n)) : nullptr; }
    // Calls a script function with int/string params given as a filler.
    template <class Fill>
    std::vector<uint8_t> call(const char* n, Fill fill) {
        Function* f = fn(n);
        std::vector<uint8_t> parms(size_t(f ? std::max(f->props_size, 16) : 16), 0);
        if (!f) { std::printf("    no function %s\n", n); return parms; }
        fill(f, parms.data());
        try {
            vm.call(self, f, parms.data());
        } catch (const VmError& e) {
            std::printf("    VmError: %s\n", e.message.c_str());
            ++g_failures;
        }
        return parms;
    }
};

int32_t ret_int(TestWorld& w, const char* fn, const std::vector<uint8_t>& p) {
    Function* f = w.fn(fn);
    if (!f || !f->return_prop) return INT32_MIN;
    int32_t v;
    std::memcpy(&v, p.data() + f->return_prop->offset, 4);
    return v;
}

// Builds the TCore package with Object (natives) and Thing (script).
enum class RedirectOn { None, BeginState, EndState };

std::vector<uint8_t> build_world(RedirectOn redirect = RedirectOn::None) {
    Fixture x;
    PkgBuilder& b = x.b;
    const int32_t thing = b.add_export(0, x.object, 0, "Thing");

    // Natives on TCore.Object (indices from the game's Core).
    int32_t n_add = x.native("Add_IntInt", 146, {{x.intp, PARM}, {x.intp, PARM}, {x.intp, RET}}, x.object);
    int32_t n_less = x.native("Less_IntInt", 150, {{x.intp, PARM}, {x.intp, PARM}, {x.boolp, RET}}, x.object, n_add);
    int32_t n_and = x.native("AndAnd_BoolBool", 130, {{x.boolp, PARM}, {x.boolp, PARM}, {x.boolp, RET}}, x.object, n_less);
    int32_t n_cat = x.native("Concat_StrStr", 112, {{x.strp, PARM}, {x.strp, PARM}, {x.strp, RET}}, x.object, n_and);
    int32_t n_inc = x.native("AddAdd_PreInt", 163, {{x.intp, OUT}, {x.intp, RET}}, x.object, n_cat);
    int32_t n_goto = x.native("GotoState", 113,
                              {{x.namep, PARM | CPF_OptionalParm}, {x.namep, PARM | CPF_OptionalParm},
                               {x.boolp, PARM | CPF_OptionalParm}, {x.boolp, PARM | CPF_OptionalParm}},
                              x.object, n_inc);
    x.class_body(x.object, 0, n_goto);

    // Thing's instance variables.
    const int32_t counter = b.add_export(x.intp, 0, thing, "Counter");
    const int32_t items = b.add_export(x.arrp, 0, thing, "Items");
    const int32_t items_inner = b.add_export(x.intp, 0, items, "Items");

    // ---- AddOne(int A): return A + 1;
    int32_t f_addone = b.add_export(x.fn_class, 0, thing, "AddOne");
    int32_t a_A = b.add_export(x.intp, 0, f_addone, "A");
    int32_t a_R = b.add_export(x.intp, 0, f_addone, "ReturnValue");
    {
        Asm s(b);
        s.t(EX_Return).t(146).local(a_A).t(EX_IntOne).t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(a_A, a_R, PARM);
        x.prop_body(a_R, 0, RET);
        x.func_body(f_addone, a_A, &s, FUNC_Defined, 0, 0);
    }

    // ---- SumTo(int N): I=0; T=0; while (I < N) { T = T + I; ++I; } return T;
    int32_t f_sum = b.add_export(x.fn_class, 0, thing, "SumTo");
    int32_t s_N = b.add_export(x.intp, 0, f_sum, "N");
    int32_t s_R = b.add_export(x.intp, 0, f_sum, "ReturnValue");
    int32_t s_I = b.add_export(x.intp, 0, f_sum, "I");
    int32_t s_T = b.add_export(x.intp, 0, f_sum, "T");
    {
        Asm s(b);
        s.t(EX_Let).local(s_I).t(EX_IntZero);
        s.t(EX_Let).local(s_T).t(EX_IntZero);
        int32_t loop = s.mem;
        s.t(EX_JumpIfNot);
        size_t exit_hole = s.hole();
        s.t(150).local(s_I).local(s_N).t(EX_EndFunctionParms);
        s.t(EX_Let).local(s_T).t(146).local(s_T).local(s_I).t(EX_EndFunctionParms);
        s.t(163).local(s_I).t(EX_EndFunctionParms);
        s.t(EX_Jump).u16(uint16_t(loop));
        s.patch(exit_hole, s.mem);
        s.t(EX_Return).local(s_T);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(s_N, s_R, PARM);
        x.prop_body(s_R, s_I, RET);
        x.prop_body(s_I, s_T, 0);
        x.prop_body(s_T, 0, 0);
        x.func_body(f_sum, s_N, &s, FUNC_Defined, 0, f_addone);
    }

    // ---- Greet(string Who, optional string Suffix = "!"): return "Hi " $ Who $ Suffix;
    int32_t f_greet = b.add_export(x.fn_class, 0, thing, "Greet");
    int32_t g_who = b.add_export(x.strp, 0, f_greet, "Who");
    int32_t g_suf = b.add_export(x.strp, 0, f_greet, "Suffix");
    int32_t g_R = b.add_export(x.strp, 0, f_greet, "ReturnValue");
    {
        Asm s(b);
        s.t(EX_DefaultParmValue);
        size_t skip = s.hole();
        int32_t from = s.mem;
        s.str("!").t(EX_EndParmValue);
        s.patch(skip, s.mem - from);
        s.t(EX_Return).t(112).t(112).str("Hi ").local(g_who).t(EX_EndFunctionParms)
            .local(g_suf).t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(g_who, g_suf, PARM);
        x.prop_body(g_suf, g_R, PARM | CPF_OptionalParm);
        x.prop_body(g_R, 0, RET);
        x.func_body(f_greet, g_who, &s, FUNC_Defined | FUNC_HasOptionalParms, 0, f_sum);
    }

    // ---- CallGreet(): return Greet("Bob");   CallGreet2(): return Greet("Bob", "?");
    int32_t f_cg = b.add_export(x.fn_class, 0, thing, "CallGreet");
    int32_t cg_R = b.add_export(x.strp, 0, f_cg, "ReturnValue");
    {
        Asm s(b);
        s.t(EX_Return).t(EX_VirtualFunction).name("Greet").str("Bob").t(EX_EmptyParmValue)
            .t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(cg_R, 0, RET);
        x.func_body(f_cg, cg_R, &s, FUNC_Defined, 0, f_greet);
    }
    int32_t f_cg2 = b.add_export(x.fn_class, 0, thing, "CallGreet2");
    int32_t cg2_R = b.add_export(x.strp, 0, f_cg2, "ReturnValue");
    {
        Asm s(b);
        s.t(EX_Return).t(EX_VirtualFunction).name("Greet").str("Bob").str("?").t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(cg2_R, 0, RET);
        x.func_body(f_cg2, cg2_R, &s, FUNC_Defined, 0, f_cg);
    }
    // ---- CallGreet3(): return Greet("Bob", Tail());   CallGreet4(): the same, Tail by its number
    // Tail is a native that reads one argument more than the code gives.
    int32_t f_tail = x.native("Tail", 201, {{x.strp, RET}}, thing, f_cg2);
    int32_t before = f_tail;
    for (const char* name : {"CallGreet3", "CallGreet4"}) {
        const int32_t fn = b.add_export(x.fn_class, 0, thing, name);
        const int32_t ret = b.add_export(x.strp, 0, fn, "ReturnValue");
        Asm s(b);
        s.t(EX_Return).t(EX_VirtualFunction).name("Greet").str("Bob");
        if (name[9] == '3') s.t(EX_FinalFunction).obj(f_tail);
        else s.t(201);
        s.t(EX_EndFunctionParms).t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(ret, 0, RET);
        x.func_body(fn, ret, &s, FUNC_Defined, 0, before);
        before = fn;
    }

    // ---- ShortCircuit(): return False && Boom();  (Boom does not exist)
    int32_t f_sc = b.add_export(x.fn_class, 0, thing, "ShortCircuit");
    int32_t sc_R = b.add_export(x.boolp, 0, f_sc, "ReturnValue");
    {
        Asm s(b);
        s.t(EX_Return).t(130).t(EX_False).t(EX_Skip);
        size_t w = s.hole();
        int32_t from = s.mem;
        s.t(EX_VirtualFunction).name("Boom").t(EX_EndFunctionParms);
        s.t(EX_EndFunctionParms);
        s.patch(w, s.mem - from);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(sc_R, 0, RET);
        x.func_body(f_sc, sc_R, &s, FUNC_Defined, 0, before);
    }

    // ---- Bump(out int X) { ++X; }   CallBump(): V = 5; Bump(V); return V;
    int32_t f_bump = b.add_export(x.fn_class, 0, thing, "Bump");
    int32_t b_X = b.add_export(x.intp, 0, f_bump, "X");
    {
        Asm s(b);
        s.t(163).t(EX_LocalOutVariable).obj(b_X).t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(b_X, 0, OUT);
        x.func_body(f_bump, b_X, &s, FUNC_Defined | FUNC_HasOutParms, 0, f_sc);
    }
    int32_t f_cb = b.add_export(x.fn_class, 0, thing, "CallBump");
    int32_t cb_R = b.add_export(x.intp, 0, f_cb, "ReturnValue");
    int32_t cb_V = b.add_export(x.intp, 0, f_cb, "V");
    {
        Asm s(b);
        s.t(EX_Let).local(cb_V).byte_int(5);
        s.t(EX_VirtualFunction).name("Bump").local(cb_V).t(EX_EndFunctionParms);
        s.t(EX_Return).local(cb_V);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(cb_R, cb_V, RET);
        x.prop_body(cb_V, 0, 0);
        x.func_body(f_cb, cb_R, &s, FUNC_Defined, 0, f_bump);
    }

    // ---- FillItems(): Items.Length = 3; Items[1] = 7; return Items.Length + Items[1];
    int32_t f_fill = b.add_export(x.fn_class, 0, thing, "FillItems");
    int32_t fi_R = b.add_export(x.intp, 0, f_fill, "ReturnValue");
    {
        Asm s(b);
        s.t(EX_Let).t(EX_DynArrayLength).inst(items).byte_int(3);
        s.t(EX_Let).t(EX_DynArrayElement).t(EX_IntOne).inst(items).byte_int(7);
        s.t(EX_Return).t(146).t(EX_DynArrayLength).inst(items)
            .t(EX_DynArrayElement).t(EX_IntOne).inst(items).t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(fi_R, 0, RET);
        x.func_body(f_fill, fi_R, &s, FUNC_Defined, 0, f_cb);
    }

    // ---- SumItems(): foreach Items(E) T = T + E; return T;
    int32_t f_si = b.add_export(x.fn_class, 0, thing, "SumItems");
    int32_t si_R = b.add_export(x.intp, 0, f_si, "ReturnValue");
    int32_t si_E = b.add_export(x.intp, 0, f_si, "E");
    int32_t si_T = b.add_export(x.intp, 0, f_si, "T");
    {
        Asm s(b);
        s.t(EX_DynArrayIterator).inst(items).local(si_E).t(0).t(EX_Nothing);
        size_t end = s.hole();
        s.t(EX_Let).local(si_T).t(146).local(si_T).local(si_E).t(EX_EndFunctionParms);
        s.t(EX_IteratorNext);
        s.patch(end, s.mem);
        s.t(EX_IteratorPop);
        s.t(EX_Return).local(si_T);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(si_R, si_E, RET);
        x.prop_body(si_E, si_T, 0);
        x.prop_body(si_T, 0, 0);
        x.func_body(f_si, si_R, &s, FUNC_Defined, 0, f_fill);
    }

    // ---- state Waiting { event BeginState(name Prev) { Counter = 42; } }
    //      Enter(): GotoState('Waiting'); return Counter;
    int32_t st = b.add_export(x.state_class, 0, thing, "Waiting");
    int32_t f_bs = b.add_export(x.fn_class, 0, st, "BeginState");
    int32_t bs_P = b.add_export(x.namep, 0, f_bs, "PreviousStateName");
    int32_t f_es = 0;
    if (redirect == RedirectOn::EndState) {
        f_es = b.add_export(x.fn_class, 0, st, "EndState");
        int32_t es_P = b.add_export(x.namep, 0, f_es, "NextStateName");
        Asm s(b);
        s.t(EX_VirtualFunction).name("RedirectState").t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(es_P, 0, PARM);
        x.func_body(f_es, es_P, &s, FUNC_Defined | FUNC_Event, 0, 0);
    }
    {
        Asm s(b);
        s.t(EX_Let).inst(counter).byte_int(42);
        if (redirect == RedirectOn::BeginState)
            s.t(EX_VirtualFunction).name("RedirectState").t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(bs_P, 0, PARM);
        x.func_body(f_bs, bs_P, &s, FUNC_Defined | FUNC_Event, 0, f_es);
        Asm state_code(b);
        state_code.t(EX_Stop);
        while ((state_code.mem + 1) % 4 != 0) state_code.t(EX_Nothing);
        state_code.t(EX_LabelTable);
        const uint16_t labels = uint16_t(state_code.mem);
        state_code.name("Resume").i32(0).name("None").i32(0xFFFF);
        Bytes& c = b.body(st);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(f_si).i32(f_bs);
        c.i32(state_code.mem).i32(int32_t(state_code.code.size())).raw(state_code.code);
        const uint64_t probes = (uint64_t{1} << 16) | (f_es ? uint64_t{1} << 17 : 0);
        c.u64(probes).u64(UINT64_MAX).u16(labels).u32(0).i32(f_es ? 2 : 1);
        b.put_name(c, "BeginState");
        c.i32(f_bs);
        if (f_es) {
            b.put_name(c, "EndState");
            c.i32(f_es);
        }
    }
    int32_t f_enter = b.add_export(x.fn_class, 0, thing, "Enter");
    int32_t en_R = b.add_export(x.intp, 0, f_enter, "ReturnValue");
    {
        Asm s(b);
        s.t(113).t(EX_NameConst).name("Waiting").t(EX_EmptyParmValue).t(EX_EmptyParmValue)
            .t(EX_EmptyParmValue).t(EX_EndFunctionParms);
        s.t(EX_Return).inst(counter);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(en_R, 0, RET);
        x.func_body(f_enter, en_R, &s, FUNC_Defined, 0, st);
    }

    // ---- NullContext(): V = None.AddOne(1) + 0; return 7;
    //      The context's stored skip is wrong on purpose (the game has such
    //      skips); the VM must skip the exact sub-expression.
    int32_t f_nc = b.add_export(x.fn_class, 0, thing, "NullContext");
    int32_t nc_R = b.add_export(x.intp, 0, f_nc, "ReturnValue");
    int32_t nc_V = b.add_export(x.intp, 0, f_nc, "V");
    int32_t nc_Text = b.add_export(x.strp, 0, f_nc, "Text");
    int32_t nc_List = b.add_export(x.arrp, 0, f_nc, "List");
    int32_t nc_Inner = b.add_export(x.strp, 0, nc_List, "List");
    {
        Asm s(b);
        s.t(EX_Let).local(nc_V).t(EX_Context).t(EX_NoObject).u16(3).obj(a_R).t(0);
        s.t(EX_VirtualFunction).name("AddOne").t(EX_IntOne).t(EX_EndFunctionParms);
        // Keep the lvalue type even when the object is absent so the
        // evaluated but discarded string's storage can be destroyed.
        s.t(EX_Let).t(EX_Context).t(EX_NoObject).u16(9).obj(nc_Text).t(13)
            .inst(nc_Text).str("discarded string");
        s.t(EX_Let).t(EX_DynArrayElement).t(EX_IntZero)
            .t(EX_Context).t(EX_NoObject).u16(9).obj(nc_List).t(0)
            .inst(nc_List).str("discarded element");
        s.t(EX_Let).t(EX_DynArrayLength)
            .t(EX_Context).t(EX_NoObject).u16(9).obj(nc_List).t(0)
            .inst(nc_List).t(EX_IntOne);
        s.t(EX_Return).t(EX_IntConstByte).t(7);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(nc_R, nc_V, RET);
        x.prop_body(nc_V, nc_Text, 0);
        x.prop_body(nc_Text, nc_List, 0);
        x.prop_body(nc_List, 0, 0, nc_Inner, true);
        x.prop_body(nc_Inner, 0, 0);
        x.func_body(f_nc, nc_R, &s, FUNC_Defined, 0, f_enter);
    }

    // ---- auto state Busy { Begin: Counter += 1; LatentWait(); Counter += 10; Stop; }
    //      LatentWait is a latent native registered by the test.
    int32_t n_wait = b.add_export(x.fn_class, 0, thing, "LatentWait");
    x.func_body(n_wait, 0, nullptr, FUNC_Native | FUNC_Final | FUNC_Latent, 0, counter);
    int32_t busy = b.add_export(x.state_class, 0, thing, "Busy");
    {
        Asm s(b);
        s.t(EX_Let).inst(counter).t(146).inst(counter).t(EX_IntOne).t(EX_EndFunctionParms);
        s.t(EX_FinalFunction).obj(n_wait).t(EX_EndFunctionParms);
        s.t(EX_Let).inst(counter).t(146).inst(counter).byte_int(10).t(EX_EndFunctionParms);
        s.t(EX_Stop);
        const int32_t redirected = s.mem;
        s.t(EX_Let).inst(counter).byte_int(73);
        s.t(EX_Stop);
        std::vector<std::pair<std::string, int32_t>> hops;
        for (int i = 0; i < 6; ++i) {
            hops.emplace_back("Hop" + std::to_string(i), s.mem);
            s.t(EX_GotoLabel).t(EX_NameConst).name(i == 5 ? "Redirected" : "Hop" + std::to_string(i + 1));
        }
        while ((s.mem + 1) % 4 != 0) s.t(EX_Nothing);  // label entries are 4-aligned
        s.t(EX_LabelTable);
        const int32_t table = s.mem;
        s.name("Begin").i32(0).name("Redirected").i32(redirected);
        for (const auto& [label, offset] : hops) s.name(label).i32(offset);
        s.name("None").i32(0xFFFF);
        Bytes& c = b.body(busy);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(n_wait).i32(0);  // SuperField, Next, Children
        c.i32(s.mem).i32(int32_t(s.code.size())).raw(s.code);
        c.u64(0).u64(0).u16(uint16_t(table)).u32(STATE_Auto).i32(0);
    }

    // ---- state Errand { Begin: Stop; }, pushed by a test over Busy.
    int32_t errand = b.add_export(x.state_class, 0, thing, "Errand");
    {
        Asm s(b);
        s.t(EX_Stop);
        while ((s.mem + 1) % 4 != 0) s.t(EX_Nothing);
        s.t(EX_LabelTable);
        const int32_t table = s.mem;
        s.name("Begin").i32(0).name("None").i32(0xFFFF);
        Bytes& c = b.body(errand);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(busy).i32(0);
        c.i32(s.mem).i32(int32_t(s.code.size())).raw(s.code);
        c.u64(0).u64(0).u16(uint16_t(table)).u32(0).i32(0);
    }

    x.prop_body(counter, items, 0);
    x.prop_body(items, f_nc, 0, items_inner, true);
    x.prop_body(items_inner, 0, 0);
    x.class_body(thing, x.object, errand);
    return b.build();
}

bool register_state_redirect(TestWorld& world, NativeFn action) {
    Function* redirect = world.fn("LatentWait");
    if (!redirect) return false;
    world.thing->funcs[name_key(names().make("RedirectState"))] = redirect;
    return world.vm.register_native(redirect->path(), action);
}

auto no_args = [](Function*, uint8_t*) {};

}  // namespace

TEST(vm_unload_path_runs_preserve_duplicate_order_and_reinsert) {
    PathIndex paths;
    Object a, b, dead;
    for (int i = 0; i < 80; ++i) {
        const auto key = "Level." + std::to_string(i);
        paths.add(key, i % 7 < 2 ? &dead : &a);
        paths.add(key, &dead);
        if (i % 7 >= 2) paths.add(key, &b);
    }
    paths.remove({&dead});
    for (int i = 0; i < 80; ++i) {
        const auto key = "Level." + std::to_string(i);
        size_t count = 0;
        auto* matches = paths.lookup(key, &count);
        if (i % 7 < 2) {
            CHECK(!matches);
            paths.add(key, &dead);
        } else {
            CHECK(matches && count == 2 && matches[0] == &a && matches[1] == &b);
        }
    }
    CHECK_EQ(paths.size(), size_t(80));
    paths.remove({&dead, &a, &b});
    CHECK_EQ(paths.size(), size_t(0));
}

TEST(vm_unload_clears_only_real_object_constants_and_forgets_export_children) {
    Linker lk;
    CHECK(lk.link());
    PkgBuilder b;
    const int core = b.import("Core", "Package", 0, "Core");
    const int cls = b.import("Core", "Class", core, "Object");
    const int parent = b.add_export(cls, 0, 0, "Parent");
    const int child = b.add_export(cls, 0, parent, "Child");
    for (int item : {parent, child}) {
        b.body(item).i32(0);
        b.put_name(b.body(item), "None");
    }
    const auto bytes = b.build();
    auto* script = lk.find_class("Core.Class");
    CHECK(script);
    if (!script) return;
    for (int round = 0; round < 2; ++round) {
        std::string error;
        std::vector<Object*> exports;
        CHECK(lk.link_package(Package::load("Room", bytes, &error), &exports, &error));
        CHECK_EQ(exports.size(), size_t(2));
        if (exports.size() != 2) return;
        const auto id = exports[1]->id;
        CHECK(!lk.find_export_child(exports[0], names().make("Missing")));
        CHECK(lk.find_export_child(exports[0], names().make("Object")) == exports[1]);
        CHECK(lk.find_export_child(exports[0], names().make("Object")) == exports[1]);
        // The name operand contains a byte-for-byte false positive.
        auto& code = script->script;
        code.assign(19, 0);
        code[0] = EX_NameConst;
        code[1] = code[9] = EX_ObjectConst;
        std::memcpy(code.data() + 2, &id, sizeof id);
        std::memcpy(code.data() + 10, &id, sizeof id);
        code[18] = EX_EndOfScript;
        CHECK(lk.unload_package("Room", {exports[0], exports[1]}));
        CHECK_EQ(mem_u32(code.data() + 2), id);
        CHECK_EQ(mem_u32(code.data() + 10), 0u);
    }
}

// A class asked for by a literal is remembered until a path of the linker changes.
TEST(vm_class_of_a_literal_follows_the_packages) {
    Linker lk;
    CHECK(lk.link());
    PkgBuilder b;
    const int core = b.import("Core", "Package", 0, "Core");
    const int cls = b.import("Core", "Class", core, "Object");
    const int thing = b.add_export(0, 0, 0, "Thing");
    const int plain = b.add_export(cls, 0, 0, "Plain");
    {
        Bytes& c = b.body(thing);
        c.i32(0).i32(0).i32(0).i32(0).i32(0).i32(0);
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);
        c.u32(0).i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        b.put_name(c, "None");
        c.i32(0);
    }
    b.body(plain).i32(0);
    b.put_name(b.body(plain), "None");
    const auto bytes = b.build();
    const auto twice = [&](Class* expected) {
        for (int i = 0; i < 2; ++i) {
            CHECK(lk.find_class("Room.Thing") == expected);
            CHECK(lk.find_class("Room.Plain") == nullptr);  // not a class
            CHECK(lk.find_class("Core.Class") != nullptr);
        }
        CHECK(lk.find_class(std::string("Room.Thing")) == expected);
        // The same buffer with another text is not a literal.
        char path[] = "Room.Thing";
        CHECK(lk.find_class(path) == expected);
        path[0] = 'B';
        CHECK(lk.find_class(path) == nullptr);
    };
    twice(nullptr);
    std::string error;
    std::vector<Object*> exports;
    CHECK(lk.link_package(Package::load("Room", bytes, &error), &exports, &error));
    if (exports.size() != 2) throw std::runtime_error("the package did not link: " + error);
    CHECK(exports[0]->kind == ObjKind::Class);
    twice(static_cast<Class*>(exports[0]));
    // Nobody finds a class that left, even while its path is still in the index.
    exports[0]->lifetime |= kLeft;
    twice(nullptr);
    exports[0]->lifetime &= ~kLeft;
    // Every change of the index gives it another revision.
    PathIndex paths;
    Object a, c;
    uint32_t seen = paths.revision();
    const auto changed = [&] {
        const uint32_t before = seen;
        seen = paths.revision();
        return seen != before;
    };
    paths.add("Room.A", &a);
    CHECK(changed());
    paths.add("Room.A", &c);
    CHECK(changed());
    size_t count = 0;
    paths.lookup("Room.A", &count);
    CHECK(!changed());
    paths.remove({&c});
    CHECK(changed());
    Object* list[] = {&a};
    paths.remove(list, 1);
    CHECK(changed());
    // A level that is taken over gives one too, entering its paths later does not.
    PathIndex level;
    level.add("Room.B", &a);
    paths.absorb(level);
    CHECK(changed());
    CHECK(paths.settle());
    CHECK(!changed());
    CHECK(paths.contains("Room.B"));
    // Two linkers do not share an answer.
    Linker other;
    CHECK(other.link());
    CHECK(other.find_class("Core.Class") != lk.find_class("Core.Class"));
}

namespace {
constexpr const char* campaign_paths[] = {
    "Core.Object.InverseTransformVector", "Core.Object.InverseTransformNormal",
    "Engine.CoverLink.GetSlotMarker", "Engine.CoverLink.AutoAdjustSlot",
    "Engine.LensFlareSource.SetTemplate", "Engine.FogVolumeDensityComponent.SetEnabled",
};
}  // namespace

TEST(vm_campaign_natives_leave_alice_unbound) {
    // Supply identically named exports so this catches accidental registration.
    Fixture core, engine;
    auto vector = core.native("InverseTransformVector", 0, {}, core.object);
    auto normal = core.native("InverseTransformNormal", 0, {}, core.object, vector);
    core.class_body(core.object, 0, normal);
    engine.class_body(engine.object, 0, 0);
    for (const char* name : {"CoverLink", "LensFlareSource", "FogVolumeDensityComponent"}) {
        const auto cls = engine.b.add_export(0, 0, 0, name);
        const std::string prefix = std::string("Engine.") + name + ".";
        int32_t first = 0;
        for (const char* path : campaign_paths)
            if (std::string(path).find(prefix) == 0)
                first = engine.native(path + prefix.size(), 0, {}, cls, first);
        engine.class_body(cls, 0, first);
    }
    Linker lk;
    lk.add_package(Package::load("Core", core.b.build(), nullptr));
    lk.add_package(Package::load("Engine", engine.b.build(), nullptr));
    CHECK(lk.link());
    CHECK(lk.profile() == GameProfile::Alice);
    Vm vm(lk);
    World world(lk, vm);
    vm.register_core_natives();
    register_engine_actor_natives(vm, world);
    for (const char* path : campaign_paths) {
        auto* fn = static_cast<Function*>(lk.find(path, "Function"));
        CHECK(fn && !vm.native_of(fn));
    }
}

TEST(vm_campaign_natives_retail_pc) {
    const char* data = std::getenv("ME_SP00_DATA");
    if (!data) return;
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const std::string&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("Campaign native fixture failed to boot");
    auto& lk = runtime.linker;
    auto& vm = *runtime.vm;
    World world(lk, vm);
    register_engine_actor_natives(vm, world);
    Function* functions[6]{};
    for (size_t i = 0; i < 6; ++i) {
        auto* fn = static_cast<Function*>(lk.find(campaign_paths[i], "Function"));
        CHECK(fn && vm.native_of(fn) && fn->inative == 0);
        if (!fn || !vm.native_of(fn)) return;
        functions[i] = fn;
    }
    auto [vector, normal, get_marker, adjust, set_template, set_enabled] = functions;
    auto make = [&](const char* name) { return vm.new_object(lk.find_class(name), nullptr, {}); };

    // Captured with 32-bit d3dx10_35 and the retail X,Z,Y,W scalar sums.
    // The third case has a non-affine fourth column (no perspective divide).
    auto transform = [&](const float (&matrix)[16], const uint32_t (&point)[3],
                         const uint32_t (&direction)[3]) {
        for (auto* fn : {vector, normal}) {
            const auto* tm = fn->find_prop(names().make("TM"));
            const auto* a = fn->find_prop(names().make("A"));
            CHECK(tm && tm->offset == 0 && tm->elem_size == 64);
            CHECK(a && a->offset == 64 && a->elem_size == 12);
            CHECK(fn->return_prop && fn->return_prop->elem_size == 12);
            if (!tm || !a || !fn->return_prop) return;
            std::vector<uint8_t> p(fn->props_size);
            const Vec3 v{3,-5,7};
            std::memcpy(p.data() + tm->offset, matrix, sizeof matrix);
            std::memcpy(p.data() + a->offset, &v, sizeof v);
            vm.call(nullptr, fn, p.data());
            for (int j = 0; j < 3; ++j)
                CHECK_EQ(mem_u32(p.data() + fn->return_prop->offset + 4*j),
                         fn == vector ? point[j] : direction[j]);
        }
    };
    transform({2,1,0,0, 0,3,-1,0, 1,0,4,0, 9,-7,11,1},
              {0xc02c8591,0x3fc8590c,0xbf1bd37a}, {0x3f5e9bd3,0xbffa6f4e,0x3fa1642d});
    transform({0,2,0,0, -4,0,0,0, 0,0,.5f,0, 5,3,-2,1},
              {0xc07ffffe,0x3efffffe,0x418fffff}, {0xc01fffff,0xbf3fffff,0x415fffff});
    transform({1,2,0,1, 0,1,0,0, 0,0,2,0, 2,1,3,1},
              {0xbf7ffffe,0xc09fffff,0x3f000002}, {0xc03fffff,0xbffffffe,0xbf7ffffc});
    transform({1.25f,2.1f,.75f,.1f, .125f,1.3f,.875f,.375f, .125f,-2,2,.1f, 2,1.5f,3.2f,1},
              {0xbeb0c048,0xc019fe2d,0x3ff140d6}, {0x3fecf61c,0xc0056a8c,0x40528817});
    transform({1,0,0,0, 0,1,0,0, 0,0,3,0, 5,3,-2,1},
              {0xc0000000,0xc1000000,0x40400001}, {0x40400000,0xc0a00000,0x40155556});
    transform({}, {0,0,0}, {0,0,0});

    Object* link = make("Engine.CoverLink");
    Object* marker = make("Engine.CoverSlotMarker");
    auto* slots = world.prop_of(link, "Slots");
    auto* inner = prop_inner(slots);
    auto* layout = prop_struct_type(inner);
    auto* field = layout ? layout->find_prop(names().make("SlotMarker")) : nullptr;
    CHECK(field && field->pk == PropKind::Object);
    if (!field) return;
    auto& arr = *reinterpret_cast<ScriptArray*>(link->props + slots->offset);
    prop_destroy(slots, link->props + slots->offset);
    array_resize(arr, 2, inner->elem_size);
    auto* slot = static_cast<uint8_t*>(arr.data) + inner->elem_size;
    std::memcpy(slot + field->offset, &marker, sizeof marker);
    auto lookup = [&](Object* self, int32_t index) {
        std::vector<uint8_t> p(get_marker->props_size, 0xff);
        std::memcpy(p.data(), &index, sizeof index);
        vm.call(self, get_marker, p.data());
        Object* result = nullptr;
        std::memcpy(&result, p.data() + get_marker->return_prop->offset, sizeof result);
        return result;
    };
    CHECK(lookup(link, 1) == marker);
    CHECK(!lookup(link, -1) && !lookup(link, 0) && !lookup(link, 2) && !lookup(nullptr, 1));
    const std::vector<uint8_t> before(slot, slot + inner->elem_size);
    for (int32_t index : {-1, 1, 2}) {
        for (uint32_t lean : {0u, 1u}) {
            std::vector<uint8_t> p(adjust->props_size, 0xff);
            std::memcpy(p.data(), &index, 4);
            std::memcpy(p.data() + 4, &lean, 4);
            vm.call(link, adjust, p.data());
            CHECK_EQ(mem_u32(p.data() + adjust->return_prop->offset), 0u);
            CHECK(std::memcmp(before.data(), slot, before.size()) == 0);
        }
    }

    auto* source = make("Engine.LensFlareSource");
    auto* component = make("Engine.LensFlareComponent");
    auto* flare = make("Engine.LensFlare");
    auto* ref = world.prop_of(source, "LensFlareComp");
    CHECK(ref && ref->pk == PropKind::Component && !set_template->return_prop);
    if (!ref) return;
    auto set = [&](Object* value) {
        vm.call(source, set_template, reinterpret_cast<uint8_t*>(&value));
    };
    Object* none = nullptr;
    std::memcpy(source->props + ref->offset, &none, sizeof none);
    set(flare);
    std::memcpy(source->props + ref->offset, &component, sizeof component);
    world.set_bool(component, "bAutoActivate", true);
    world.set_bool(component, "bIsActive", false);
    const char* fields[] = {"OuterCone", "InnerCone", "ConeFudgeFactor", "Radius"};
    for (int i = 0; i < 4; ++i) world.set_float(flare, fields[i], 11.f + i);
    set(flare);
    CHECK(world.get_object(component, "Template") == flare);
    CHECK(world.get_bool(component, "bIsActive") && world.get_bool(component, "bNeedsReattach"));
    for (int i = 0; i < 4; ++i) CHECK_EQ(world.get_float(component, fields[i]), 11.f + i);
    world.set_bool(component, "bNeedsReattach", false);
    world.set_float(flare, "Radius", 55.f);
    set(flare);
    CHECK(!world.get_bool(component, "bNeedsReattach"));
    CHECK_EQ(world.get_float(component, "Radius"), 14.f);
    set(nullptr);
    CHECK(!world.get_object(component, "Template") && world.get_bool(component, "bNeedsReattach"));
    CHECK(world.get_bool(component, "bIsActive"));
    CHECK_EQ(world.get_float(component, "Radius"), 14.f);
    world.set_bool(component, "bAutoActivate", false);
    world.set_bool(component, "bIsActive", false);
    set(flare);
    CHECK(!world.get_bool(component, "bIsActive"));
    CHECK_EQ(world.get_float(component, "Radius"), 55.f);
    component->flags |= RF_PendingKill;
    set(nullptr);
    CHECK(world.get_object(component, "Template") == flare);

    Object* fog = make("Engine.FogVolumeDensityComponent");
    CHECK(!set_enabled->return_prop);
    world.set_bool(fog, "bEnabled", false);
    world.set_bool(fog, "bNeedsUpdateTransform", true);
    auto toggle = [&](Object* self, uint32_t value) {
        vm.call(self, set_enabled, reinterpret_cast<uint8_t*>(&value));
    };
    toggle(nullptr, 1);
    toggle(fog, 1);
    CHECK(world.get_bool(fog, "bEnabled") && world.get_bool(fog, "bNeedsReattach"));
    world.set_bool(fog, "bNeedsReattach", false);
    toggle(fog, 1);
    CHECK(!world.get_bool(fog, "bNeedsReattach"));
    toggle(fog, 0);
    CHECK(!world.get_bool(fog, "bEnabled") && world.get_bool(fog, "bNeedsReattach"));
    CHECK(world.get_bool(fog, "bNeedsUpdateTransform"));
    fog->flags |= RF_PendingKill;
    toggle(fog, 1);
    CHECK(!world.get_bool(fog, "bEnabled"));
}

TEST(vm_world_links) {
    TestWorld w(build_world());
    CHECK(w.thing != nullptr);
    CHECK(w.self != nullptr);
    CHECK_EQ(w.lk.stats().fields_failed, 0);
    CHECK_EQ(w.lk.stats().scripts_failed, 0);
    CHECK_EQ(w.vm.native_count(), size_t(6));
}

TEST(vm_add_one) {
    TestWorld w(build_world());
    auto p = w.call("AddOne", [](Function* f, uint8_t* b) { put_int(b + f->own_props[0]->offset, 41); });
    CHECK_EQ(ret_int(w, "AddOne", p), 42);
}

TEST(vm_recursion_limit_unwinds_before_the_next_call) {
    TestWorld w(build_world());
    auto* fn = w.fn("AddOne");
    auto saved = fn->script;
    fn->script = {EX_Return, EX_FinalFunction, 0, 0, 0, 0, 0, 0, 0, 0,
                  EX_IntOne, EX_EndFunctionParms, EX_EndOfScript};
    std::memcpy(fn->script.data() + 2, &fn->id, 4);
    uint8_t parms[16]{};
    bool rejected = false;
    try {
        w.vm.call(w.self, fn, parms);
    } catch (const VmError& error) {
        rejected = error.message.find("script recursion limit") != std::string::npos;
    }
    CHECK(rejected);
    fn->script = std::move(saved);
    auto p = w.call("AddOne", [](Function* f, uint8_t* b) { put_int(b + f->own_props[0]->offset, 41); });
    CHECK_EQ(ret_int(w, "AddOne", p), 42);
}

TEST(vm_unrecognized_bodies_preserve_virtual_calls_and_fast_path_stats) {
    TestWorld w(build_world());
    VmStats reference{};
    for (auto mode : {VmFastPath::Off, VmFastPath::On, VmFastPath::Check}) {
        w.vm.configure_fast_paths(mode);
        const auto start = w.vm.stats();
        for (int n : {0, 7, 17}) {
            auto sum = w.call("SumTo", [n](Function* f, uint8_t* b) {
                put_int(b + f->own_props.front()->offset, n);
            });
            CHECK_EQ(ret_int(w, "SumTo", sum), n * (n - 1) / 2);
            // Reuse the virtual call site, including a writable out parameter.
            auto bump = w.call("CallBump", no_args);
            CHECK_EQ(ret_int(w, "CallBump", bump), 6);
            auto text = w.call("CallGreet", no_args);
            auto* result = reinterpret_cast<ScriptArray*>(text.data() + w.fn("CallGreet")->return_prop->offset);
            CHECK(str_get(*result) == "Hi Bob!");
            array_free(*result);
        }
        const auto& end = w.vm.stats();
        VmStats delta{end.steps - start.steps, end.calls - start.calls,
                      end.native_calls - start.native_calls, end.max_depth};
        if (mode == VmFastPath::Off) reference = delta;
        CHECK_EQ(delta.steps, reference.steps);
        CHECK_EQ(delta.calls, reference.calls);
        CHECK_EQ(delta.native_calls, reference.native_calls);
        CHECK_EQ(delta.max_depth, reference.max_depth);
    }
    // This synthetic package contains no fingerprinted fast bodies.
    uint64_t total = 0;
    for (auto count : w.vm.fast_path_stats().by_body) total += count;
    CHECK_EQ(w.vm.fast_path_stats().runs, total);
    CHECK_EQ(total, 0u);
    CHECK_EQ(w.vm.fast_path_stats().mismatches, 0u);
}

TEST(vm_decoded_code_aligns_parameters_and_round_trips_negative_offsets) {
    // Parameter records follow the header in the same malloc block.
    CHECK_EQ(sizeof(DecodedScript) % alignof(DecodedParm), size_t(0));
    CHECK_EQ(sizeof(DecodedParm) % alignof(Property*), size_t(0));
    if constexpr (!Operand<4>::direct) {
        Object object;
        uint8_t bytes[4]{};
        const auto saved = Operand<4>::base;
        Operand<4>::base = reinterpret_cast<uintptr_t>(&object) + 8;
        const bool stored = Operand<4>::store(bytes, &object);
        const auto* decoded = Operand<4>::load<Object>(bytes);
        Operand<4>::base = saved;
        CHECK(stored);
        CHECK(decoded == &object);
        int32_t units;
        std::memcpy(&units, bytes, sizeof units);
        CHECK_EQ(units, -1);
    }
}

// The same calls in both forms of the code. The first calls of a script run it
// in its original form, so the loop goes well past the point of decoding.
TEST(vm_decoded_code_matches_the_original) {
    struct Row {
        std::string result;
        uint64_t steps, calls, natives;
        size_t log;
        bool operator==(const Row& o) const {
            return result == o.result && steps == o.steps && calls == o.calls && natives == o.natives && log == o.log;
        }
    };
    const auto play = [](VmCode mode, VmDecodedStats* stats) {
        TestWorld w(build_world());
        w.vm.configure_code(mode);
        std::vector<Row> rows;
        for (int round = 0; round < 40; ++round) {
            for (const char* name : {"AddOne", "SumTo", "CallGreet", "CallGreet2", "ShortCircuit", "CallBump",
                                     "FillItems", "SumItems", "Enter", "NullContext"}) {
                Function* f = w.fn(name);
                CHECK(f != nullptr);
                if (!f) continue;
                const auto start = w.vm.stats();
                const size_t log = w.vm.log().size();
                auto parms = w.call(name, [&](Function* fn, uint8_t* b) {
                    for (const auto* p : fn->own_props)
                        if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm)) put_int(b + p->offset, round);
                });
                std::string result;
                if (f->return_prop && f->return_prop->pk == PropKind::Str) {
                    auto& text = *reinterpret_cast<ScriptArray*>(parms.data() + f->return_prop->offset);
                    result = str_get(text);
                    array_free(text);
                } else {
                    result = std::to_string(ret_int(w, name, parms));
                }
                const auto& end = w.vm.stats();
                rows.push_back({result, end.steps - start.steps, end.calls - start.calls,
                                end.native_calls - start.native_calls, w.vm.log().size() - log});
            }
        }
        if (stats) *stats = w.vm.decoded_stats();
        return rows;
    };
    VmDecodedStats stats;
    const auto original = play(VmCode::Original, &stats);
    CHECK_EQ(stats.scripts, 0u);
    const auto decoded = play(VmCode::Decoded, &stats);
    CHECK_EQ(original.size(), decoded.size());
    for (size_t i = 0; i < std::min(original.size(), decoded.size()); ++i) CHECK(original[i] == decoded[i]);
    CHECK(stats.scripts >= 10);
    CHECK_EQ(stats.refused, 0u);
    CHECK(stats.bytes > 0);
}

// The engine runs the code of a function that is not marked as defined
// (Actor.PostBeginPlay). A call from script skips it.
TEST(vm_decoded_code_skips_an_undefined_function_as_the_original_does) {
    for (const VmCode mode : {VmCode::Original, VmCode::Decoded}) {
        TestWorld w(build_world());
        w.vm.configure_code(mode);
        Function* bump = w.fn("Bump");
        CHECK(bump != nullptr);
        if (!bump) return;
        bump->func_flags &= ~uint32_t(FUNC_Defined);
        for (int i = 0; i < 40; ++i) {
            auto parms = w.call("Bump", [&](Function* f, uint8_t* b) { put_int(b + f->own_props[0]->offset, i); });
            int32_t x = 0;
            std::memcpy(&x, parms.data() + bump->own_props[0]->offset, 4);
            CHECK_EQ(x, i + 1);
            CHECK_EQ(ret_int(w, "CallBump", w.call("CallBump", [](Function*, uint8_t*) {})), 5);
        }
        CHECK_EQ(bump->decoded.script != nullptr, mode == VmCode::Decoded);
    }
}

namespace {

// Thing has Pick() and Which() in the class and again in its state Waiting. The natives of the
// test change the state, the state pointer itself, or the object that a call goes through.
std::vector<uint8_t> build_calls() {
    Fixture x;
    PkgBuilder& b = x.b;
    const int32_t objp = b.import("Core", "Class", x.core, "ObjectProperty");
    const int32_t bytep = b.import("Core", "Class", x.core, "ByteProperty");
    const int32_t thing = b.add_export(0, x.object, 0, "Thing");
    const int32_t n_add = x.native("Add_IntInt", 146, {{x.intp, PARM}, {x.intp, PARM}, {x.intp, RET}}, x.object);
    const int32_t n_less = x.native("Less_IntInt", 150, {{x.intp, PARM}, {x.intp, PARM}, {x.boolp, RET}}, x.object, n_add);
    const int32_t n_inc = x.native("AddAdd_PreInt", 163, {{x.intp, OUT}, {x.intp, RET}}, x.object, n_less);
    x.class_body(x.object, 0, n_inc);
    const int32_t counter = b.add_export(x.intp, 0, thing, "Counter");
    const int32_t other = b.add_export(objp, 0, thing, "Other");
    x.prop_body(counter, other, 0);
    int32_t next = counter;

    // A script `int Name(parms) { code }` that ends with an ordinary epilogue.
    struct Fn { int32_t id, ret; std::vector<int32_t> vars; };
    const auto declare = [&](const std::string& name, std::vector<std::pair<std::string, uint64_t>> vars, int32_t outer) {
        Fn f{b.add_export(x.fn_class, 0, outer, name), 0, {}};
        for (const auto& v : vars) f.vars.push_back(b.add_export(x.intp, 0, f.id, v.first));
        f.ret = b.add_export(x.intp, 0, f.id, "ReturnValue");
        for (size_t i = 0; i < vars.size(); ++i)
            x.prop_body(f.vars[i], i + 1 < vars.size() ? f.vars[i + 1] : f.ret, vars[i].second);
        x.prop_body(f.ret, 0, RET);
        return f;
    };
    const auto define = [&](const Fn& f, Asm& s, uint32_t flags = 0, bool chained = true) {
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.func_body(f.id, f.vars.empty() ? f.ret : f.vars[0], &s, FUNC_Defined | flags, 0, chained ? next : 0);
        if (chained) next = f.id;
    };
    const auto action = [&](const std::string& name) {
        const int32_t fn = b.add_export(x.fn_class, 0, thing, name);
        const int32_t r = b.add_export(x.intp, 0, fn, "ReturnValue");
        x.prop_body(r, 0, RET);
        x.func_body(fn, r, nullptr, FUNC_Native | FUNC_Final, 0, next);
        next = fn;
        return fn;
    };
    const int32_t toggle = action("Toggle"), raw = action("RawToggle"), leave = action("Leave");

    const auto constant = [&](const char* name, uint8_t value, int32_t outer, bool chained) {
        const Fn f = declare(name, {}, outer);
        Asm s(b);
        s.t(EX_Return).byte_int(value);
        define(f, s, 0, chained);
        return f.id;
    };
    const auto pick = [&](uint8_t value, int32_t outer, bool chained) {
        const Fn f = declare("Pick", {{"A", PARM}}, outer);
        Asm s(b);
        s.t(EX_Return).t(146).local(f.vars[0]).byte_int(value).t(EX_EndFunctionParms);
        define(f, s, 0, chained);
        return f.id;
    };
    constant("Which", 1, thing, true);
    pick(100, thing, true);
    const int32_t waiting = b.add_export(x.state_class, 0, thing, "Waiting");
    {
        const Fn w = declare("Which", {}, waiting);
        const Fn p = declare("Pick", {{"A", PARM}}, waiting);
        Asm sw(b), sp(b);
        sw.t(EX_Return).byte_int(2).t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        sp.t(EX_Return).t(146).local(p.vars[0]).byte_int(200).t(EX_EndFunctionParms).t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.func_body(w.id, w.ret, &sw, FUNC_Defined, 0, p.id);
        x.func_body(p.id, p.vars[0], &sp, FUNC_Defined, 0, 0);
        Asm code(b);
        code.t(EX_Stop).t(EX_EndOfScript);
        Bytes& c = b.body(waiting);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(next).i32(w.id);
        c.i32(code.mem).i32(int32_t(code.code.size())).raw(code.code);
        c.u64(0).u64(UINT64_MAX).u16(0xFFFF).u32(0).i32(2);
        b.put_name(c, "Which");
        c.i32(w.id);
        b.put_name(c, "Pick");
        c.i32(p.id);
        next = waiting;
    }
    {   // Both(out X, out Y) { X = X + 1; Y = Y + 10; return X; }
        const Fn f = declare("Both", {{"X", OUT}, {"Y", OUT}}, thing);
        Asm s(b);
        for (int i = 0; i < 2; ++i)
            s.t(EX_Let).t(EX_LocalOutVariable).obj(f.vars[size_t(i)]).t(146).t(EX_LocalOutVariable).obj(f.vars[size_t(i)])
                .byte_int(i ? 10 : 1).t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_LocalOutVariable).obj(f.vars[0]);
        define(f, s, FUNC_HasOutParms);
    }
    {   // LeaveThenAnswer() { Leave(); return Which(); }: nobody points at this object any more.
        const Fn f = declare("LeaveThenAnswer", {}, thing);
        Asm s(b);
        s.t(EX_FinalFunction).obj(leave).t(EX_EndFunctionParms);
        s.t(EX_Return).t(EX_VirtualFunction).name("Which").t(EX_EndFunctionParms);
        define(f, s);
    }
    const auto through = [&](Asm& s) -> Asm& { return s.t(EX_Context).inst(other).u16(0).obj(counter).t(4); };
    {   // return Other.Pick(++Counter) + Counter
        const Fn f = declare("ArgumentWithEffect", {}, thing);
        Asm s(b);
        s.t(EX_Return).t(146);
        through(s).t(EX_VirtualFunction).name("Pick").t(163).inst(counter).t(EX_EndFunctionParms).t(EX_EndFunctionParms);
        s.inst(counter).t(EX_EndFunctionParms);
        define(f, s);
    }
    {   // return Pick(Toggle()): the function is found before its argument changes the state.
        const Fn f = declare("StateInArgument", {}, thing);
        Asm s(b);
        s.t(EX_Return).t(EX_VirtualFunction).name("Pick").t(EX_FinalFunction).obj(toggle).t(EX_EndFunctionParms).t(EX_EndFunctionParms);
        define(f, s);
    }
    {   // return Other.Pick(Toggle()) + Other.Which()
        const Fn f = declare("ThroughOther", {}, thing);
        Asm s(b);
        s.t(EX_Return).t(146);
        through(s).t(EX_VirtualFunction).name("Pick").t(EX_FinalFunction).obj(toggle).t(EX_EndFunctionParms).t(EX_EndFunctionParms);
        through(s).t(EX_VirtualFunction).name("Which").t(EX_EndFunctionParms).t(EX_EndFunctionParms);
        define(f, s);
    }
    {   // V = 5; Both(V, V); return V
        const Fn f = declare("SameVariableTwice", {{"V", 0}}, thing);
        Asm s(b);
        s.t(EX_Let).local(f.vars[0]).byte_int(5);
        s.t(EX_VirtualFunction).name("Both").local(f.vars[0]).local(f.vars[0]).t(EX_EndFunctionParms);
        s.t(EX_Return).local(f.vars[0]);
        define(f, s);
    }
    {   // I = 0; T = 0; while (I < 4) { T = T + T + Which() + RawToggle(); ++I; } return T
        const Fn f = declare("RawStateBetweenCalls", {{"I", 0}, {"T", 0}}, thing);
        Asm s(b);
        const int32_t i = f.vars[0], total = f.vars[1];
        const int32_t loop = s.mem;
        s.t(EX_JumpIfNot);
        const size_t end = s.hole();
        s.t(150).local(i).byte_int(4).t(EX_EndFunctionParms);
        s.t(EX_Let).local(total).t(146).t(146).local(total).local(total).t(EX_EndFunctionParms)
            .t(146).t(EX_VirtualFunction).name("Which").t(EX_EndFunctionParms)
            .t(EX_FinalFunction).obj(raw).t(EX_EndFunctionParms).t(EX_EndFunctionParms).t(EX_EndFunctionParms);
        s.t(163).local(i).t(EX_EndFunctionParms);
        s.t(EX_Jump).u16(uint16_t(loop));
        s.patch(end, s.mem);
        s.t(EX_Return).local(total);
        define(f, s);
    }
    {   // return Other.LeaveThenAnswer() + Other.Which(): Other is None after the first call.
        const Fn f = declare("GoneInsideTheCall", {}, thing);
        Asm s(b);
        s.t(EX_Return).t(146);
        through(s).t(EX_VirtualFunction).name("LeaveThenAnswer").t(EX_EndFunctionParms);
        through(s).t(EX_VirtualFunction).name("Which").t(EX_EndFunctionParms).t(EX_EndFunctionParms);
        define(f, s);
    }
    // Near(A) { return Self; } and byte Little(A) { return 5; }
    int32_t a_byte = 0;
    for (const bool object : {true, false}) {
        Fn f{b.add_export(x.fn_class, 0, thing, object ? "Near" : "Little"), 0, {}};
        f.vars.push_back(b.add_export(x.intp, 0, f.id, "A"));
        f.ret = b.add_export(object ? objp : bytep, 0, f.id, "ReturnValue");
        x.prop_body(f.vars[0], f.ret, PARM);
        x.prop_body(f.ret, 0, RET, object ? thing : 0, true);
        a_byte = f.ret;
        Asm s(b);
        s.t(EX_Return);
        if (object) s.t(EX_Self);
        else s.t(EX_ByteConst).t(5);
        define(f, s);
    }
    // Other is None where an object, an int or a byte is expected. Its arguments must not run.
    const auto near_other = [&](Asm& s) -> Asm& {
        return s.t(EX_Context).inst(other).u16(0).obj(other).t(Linker::kScriptPtrSize)
            .t(EX_VirtualFunction).name("Near").t(163).inst(counter).t(EX_EndFunctionParms).t(EX_EndFunctionParms);
    };
    {   // return Other.Near(++Counter).Which() + Counter
        const Fn f = declare("NoneForAnObject", {}, thing);
        Asm s(b);
        s.t(EX_Return).t(146).t(EX_Context);
        near_other(s).u16(0).obj(counter).t(4).t(EX_VirtualFunction).name("Which").t(EX_EndFunctionParms);
        s.inst(counter).t(EX_EndFunctionParms);
        define(f, s);
    }
    for (const bool byte : {false, true}) {   // return Pick(Other.Pick(++Counter)) + Counter, the same with int(Other.Little())
        const Fn f = declare(byte ? "NoneForAByte" : "NoneForAnInt", {}, thing);
        Asm s(b);
        s.t(EX_Return).t(146).t(EX_VirtualFunction).name("Pick");
        if (byte) s.t(EX_PrimitiveCast).t(0x3A).t(EX_Context).inst(other).u16(0).obj(a_byte).t(1);
        else through(s);
        s.t(EX_VirtualFunction).name(byte ? "Little" : "Pick").t(163).inst(counter).t(EX_EndFunctionParms)
            .t(EX_EndFunctionParms).t(EX_EndFunctionParms);
        s.inst(counter).t(EX_EndFunctionParms);
        define(f, s);
    }
    x.prop_body(other, 0, 0, thing, true);
    x.class_body(thing, x.object, next);
    // Kid is a Thing whose Which() answers 3.
    const int32_t kid = b.add_export(0, thing, 0, "Kid");
    next = 0;
    constant("Which", 3, kid, true);
    x.class_body(kid, thing, next);
    return b.build();
}

bool in_a_state(const Vm& vm, const Object* o) {
    const StateFrame* frame = vm.current_state_frame(o);
    return frame && frame->state && frame->state != o->cls;
}

}  // namespace

// Traps of a call through an object. A remembered target must follow the class and the state that
// the object has at this moment.
TEST(vm_calls_follow_the_object_and_its_state) {
    struct Row {
        int32_t result;
        uint64_t steps, calls, natives;
        std::vector<std::string> log;
        bool operator==(const Row& o) const {
            return result == o.result && steps == o.steps && calls == o.calls && natives == o.natives && log == o.log;
        }
    };
    static Object* holder;
    const auto play = [](VmCode mode, std::vector<int32_t>* last) {
        bool kid_answered = false;
        TestWorld w(build_calls());
        w.vm.configure_code(mode);
        Object* second = w.vm.new_object(w.thing, nullptr, names().make("Thing1"));
        auto* kid_class = w.lk.find_class("TCore.Kid");
        if (!kid_class) throw std::runtime_error("fixture without its second class");
        Object* kid = w.vm.new_object(kid_class, nullptr, names().make("Kid0"));
        const auto* link = w.thing->find_prop(names().make("Other"));
        const auto* counter = w.thing->find_prop(names().make("Counter"));
        if (!link || !counter) throw std::runtime_error("fixture without its variables");
        const int32_t link_at = link->offset;
        const auto point = [&](Object* to) { std::memcpy(w.self->props + link_at, &to, sizeof to); };
        holder = w.self;
        static int32_t other_at;
        other_at = link_at;
        w.vm.register_native("TCore.Thing.Toggle", [](Vm& vm, Frame& f, Object* self, uint8_t* result) {
            vm.finish(f);
            const bool in = in_a_state(vm, self);
            vm.goto_state(self, in ? Name{} : names().make("Waiting"), Name{}, false, false);
            put_int(result, 1000);
        });
        // Writes the pointer and nothing else, as a native of the engine could.
        w.vm.register_native("TCore.Thing.RawToggle", [](Vm& vm, Frame& f, Object* self, uint8_t* result) {
            vm.finish(f);
            State* waiting = nullptr;
            for (Field* field = self->cls->children; field; field = field->next)
                if (field->kind == ObjKind::State) waiting = static_cast<State*>(field);
            auto& frame = vm.state_of(self);
            frame.state = in_a_state(vm, self) ? nullptr : waiting;
            put_int(result, 0);
        });
        w.vm.register_native("TCore.Thing.Leave", [](Vm& vm, Frame& f, Object*, uint8_t* result) {
            vm.finish(f);
            Object* none = nullptr;
            std::memcpy(holder->props + other_at, &none, sizeof none);
            if (result) put_int(result, 0);
        });
        std::vector<Row> rows;
        for (int round = 0; round < 40; ++round) {
            last->clear();
            for (const bool none : {false, true}) {
                for (const char* name : {"ArgumentWithEffect", "StateInArgument", "ThroughOther", "SameVariableTwice",
                                         "RawStateBetweenCalls", "GoneInsideTheCall", "NoneForAnObject", "NoneForAnInt",
                                         "NoneForAByte"}) {
                    point(none ? nullptr : round % 2 ? w.self : round % 4 ? kid : second);
                    put_int(w.self->props + counter->offset, 0);
                    w.vm.goto_state(w.self, Name{}, Name{}, false, false);
                    w.vm.goto_state(second, round % 3 ? Name{} : names().make("Waiting"), Name{}, false, false);
                    const auto start = w.vm.stats();
                    const size_t log = w.vm.log().size();
                    const auto parms = w.call(name, no_args);
                    const auto& end = w.vm.stats();
                    rows.push_back({ret_int(w, name, parms), end.steps - start.steps, end.calls - start.calls,
                                    end.native_calls - start.native_calls,
                                    {w.vm.log().begin() + std::ptrdiff_t(log), w.vm.log().end()}});
                    last->push_back(rows.back().result);
                    // Pick() put the kid in the state: its own class answers when it leaves it.
                    kid_answered = kid_answered || (!none && round % 4 == 2 && name == std::string("GoneInsideTheCall") &&
                                                    rows.back().result == 3);
                }
            }
        }
        CHECK_EQ(w.vm.decoded_stats().refused, 0u);
        CHECK(kid_answered);
        if (mode == VmCode::Decoded) CHECK(w.vm.decoded_stats().scripts >= 11u);
        return rows;
    };
    std::vector<int32_t> last;
    const auto original = play(VmCode::Original, &last);
    // Round 39: Other is the object itself, in no state. Then Other is None.
    const std::vector<int32_t> expected{102, 1100, 1102, 16, 1 * 8 + 2 * 4 + 1 * 2 + 2, 1, 2, 202, 106,
                                        0, 1100, 0, 16, 20, 0, 0, 100, 100};
    CHECK_EQ(last.size(), expected.size());
    for (size_t i = 0; i < std::min(last.size(), expected.size()); ++i) CHECK_EQ(last[i], expected[i]);
    const bool calls = calls_slow, contexts = context_slow;
    for (int ways = 0; ways < 4; ++ways) {
        calls_slow = ways & 1;
        context_slow = ways & 2;
        const auto decoded = play(VmCode::Decoded, &last);
        CHECK_EQ(original.size(), decoded.size());
        for (size_t i = 0; i < std::min(original.size(), decoded.size()); ++i) CHECK(original[i] == decoded[i]);
    }
    calls_slow = calls;
    context_slow = contexts;
}

// Operands of a decoded script are addresses, and operators are those of Core.
TEST(vm_decoded_code_follows_a_new_operator_and_a_cleared_script) {
    TestWorld w(build_world());
    w.vm.configure_code(VmCode::Decoded);
    const auto add = [&](int32_t a) {
        return ret_int(w, "AddOne", w.call("AddOne", [&](Function* f, uint8_t* b) {
            put_int(b + f->own_props[0]->offset, a);
        }));
    };
    for (int i = 0; i < 40; ++i) CHECK_EQ(add(i), i + 1);
    Function* f = w.fn("AddOne");
    CHECK(f && f->decoded.script);
    if (!f) return;
    w.vm.register_native("TCore.Object.Add_IntInt", [](Vm& vm, Frame& frame, Object*, uint8_t* result) {
        const int32_t a = vm.get_int(frame), b = vm.get_int(frame);
        vm.finish(frame);
        put_int(result, a * 10 + b);
    });
    CHECK_EQ(add(4), 41);
    // A cloned script is decoded for itself.
    const Function clone(*f);
    CHECK(clone.decoded.script == nullptr);
    CHECK(clone.script == f->script);
    f->script[size_t(1 + 1 + 1 + Linker::kScriptPtrSize)] = EX_IntZero;
    w.vm.forget_decoded();
    CHECK_EQ(add(4), 40);
}

TEST(vm_decoded_code_outlives_a_frame_that_runs_it) {
    TestWorld w(build_world());
    w.vm.configure_code(VmCode::Decoded);
    const auto add = [&](int32_t a) {
        return ret_int(w, "AddOne", w.call("AddOne", [&](Function* f, uint8_t* b) {
            put_int(b + f->own_props[0]->offset, a);
        }));
    };
    static bool again;
    static int retired;
    static Function* fn;
    again = false;
    retired = -1;
    fn = w.fn("AddOne");
    // In the middle of the script its copy goes out of date and the script runs again.
    w.vm.register_native("TCore.Object.Add_IntInt", [](Vm& vm, Frame& frame, Object*, uint8_t* result) {
        const int32_t a = vm.get_int(frame);
        if (again) {
            again = false;
            fn->decoded.outdate();
            std::vector<uint8_t> parms(size_t(fn->props_size) + 16);
            put_int(parms.data() + fn->own_props[0]->offset, 70);
            vm.call(frame.object, fn, parms.data());
            retired = int(vm.decoded_stats().retired);
        }
        const int32_t b = vm.get_int(frame);
        vm.finish(frame);
        put_int(result, a + b);
    });
    for (int i = 0; i < 40; ++i) CHECK_EQ(add(i), i + 1);
    CHECK(fn->decoded.script);
    again = true;
    CHECK_EQ(add(5), 6);
    CHECK_EQ(retired, 1);
    CHECK_EQ(add(6), 7);
    CHECK_EQ(int(w.vm.decoded_stats().retired), 0);
}

TEST(vm_native_literal_arguments_match_expression_dispatch) {
    TestWorld w(build_world());
    const uint8_t code[] = {EX_IntZero, EX_IntOne, EX_IntConst, 123, 0, 0, 0,
                            EX_PrimitiveCast, 0x3A, EX_ByteConst, 255,
                            EX_FloatConst, 0, 0, 0xC0, 0x3F, EX_NoObject, EX_EndFunctionParms};
    Frame f;
    f.code = code;
    f.code_size = sizeof code;
    const auto start = w.vm.stats().steps;
    CHECK_EQ(w.vm.get_int(f), 0);
    CHECK_EQ(w.vm.get_int(f), 1);
    CHECK_EQ(w.vm.get_int(f), 123);
    CHECK_EQ(w.vm.get_int(f), 255);
    CHECK_EQ(w.vm.get_float(f), 1.5f);
    CHECK(w.vm.get_object(f) == nullptr);
    CHECK(w.vm.last_parm_given());
    CHECK_EQ(w.vm.stats().steps - start, 7u);
    CHECK_EQ(w.vm.get_int(f), 0);
    CHECK(!w.vm.last_parm_given());
    w.vm.finish(f);
    CHECK_EQ(f.ip, f.code_size);
    CHECK_EQ(w.vm.stats().steps - start, 8u);
}

TEST(vm_byte_cast_literal_and_nested_operand_preserve_steps) {
    TestWorld w(build_world());
    const uint8_t code[] = {EX_PrimitiveCast, 0x3A, EX_ByteConst, 255,
                            EX_PrimitiveCast, 0x3A, EX_Skip, 0, 0, EX_ByteConst, 23};
    Frame f;
    f.code = code;
    f.code_size = sizeof code;
    const auto start = w.vm.stats().steps;
    uint32_t result = 0;
    w.vm.step(f, nullptr, reinterpret_cast<uint8_t*>(&result));
    CHECK_EQ(result, 255u);
    CHECK_EQ(f.ip, 4);
    CHECK_EQ(w.vm.stats().steps - start, 2u);
    w.vm.step(f, nullptr, reinterpret_cast<uint8_t*>(&result));
    CHECK_EQ(result, 23u);
    CHECK_EQ(f.ip, f.code_size);
    CHECK_EQ(w.vm.stats().steps - start, 5u);
}

// GOG 0x0114c7f0: a package holds "Label_0" as "Label" with a number, and a script looks for it by its text.
TEST(vm_text_to_name_splits_the_number) {
    TestWorld w(build_world());
    const auto name = [&](const char* text) {
        std::vector<uint8_t> code = {EX_PrimitiveCast, 0x60, EX_StringConst};
        code.insert(code.end(), text, text + std::strlen(text) + 1);
        Frame f;
        f.code = code.data();
        f.code_size = int32_t(code.size());
        Name result;
        w.vm.step(f, nullptr, reinterpret_cast<uint8_t*>(&result));
        return result;
    };
    CHECK(name("Label_0") == names().make("Label", 1));
    CHECK(name("Label_12") == names().make("Label", 13));
    CHECK(name("Label_01") == names().make("Label_01"));
    CHECK(name("Label") == names().make("Label"));
    CHECK(name("").none());
}

TEST(vm_me_predicates_shadow_counts_and_fingerprint_rejection) {
    const char* data = std::getenv("ME_SP00_DATA");
    if (!data) return;
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const std::string&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("VM predicate fixture failed to boot");
    auto& vm = *runtime.vm;
    auto& lk = runtime.linker;
    auto invoke = [&](Function* fn, Object* self) {
        uint32_t value = 0;
        vm.call(self, fn, reinterpret_cast<uint8_t*>(&value));
        return value;
    };
    auto* fn = static_cast<Function*>(lk.find("Engine.PlayerController.IsMoveInputIgnored", "Function"));
    CHECK(fn && fn->script.size() == 21 && fn->props_size == 4);
    if (!fn || fn->script.size() != 21 || fn->props_size != 4) return;
    auto* pc = vm.new_object(static_cast<Class*>(fn->outer), nullptr, {});
    auto* input = pc->cls->find_prop(names().make("bIgnoreMoveInput"));
    CHECK(input && input->pk == PropKind::Byte);
    if (!input || input->pk != PropKind::Byte) return;
    pc->props[input->offset] = 1;
    CHECK_EQ(invoke(fn, pc), 1u);
    CHECK(fn->fast_body != 0);  // default ME registration
    for (uint8_t ignored : {0, 1, 255}) {
        pc->props[input->offset] = ignored;
        // Leave an omitted parameter pending before entering the fast body.
        const uint8_t omitted[] = {EX_EmptyParmValue};
        Frame args;
        args.code = omitted;
        args.code_size = sizeof omitted;
        vm.step(args, pc, nullptr);
        CHECK(!vm.last_parm_given());
        const auto before = vm.stats();
        CHECK_EQ(invoke(fn, pc), unsigned(ignored != 0));
        CHECK_EQ(vm.stats().steps - before.steps, 5u);
        CHECK_EQ(vm.stats().native_calls - before.native_calls, 1u);
        CHECK(vm.prop == input && vm.prop_object == pc && vm.prop_addr == pc->props + input->offset);
        CHECK(vm.last_parm_given());
    }
    pc->props[input->offset] = 1;
    vm.configure_fast_paths(VmFastPath::Check);
    CHECK_EQ(invoke(fn, pc), 1u);
    CHECK_EQ(vm.fast_path_stats().runs, 1u);
    fn->script[12] = 1;  // change only the comparison literal
    vm.configure_fast_paths(VmFastPath::Check);
    CHECK_EQ(invoke(fn, pc), 0u);
    CHECK_EQ(vm.fast_path_stats().runs, 1u);
    fn->script[12] = 0;
    input->array_dim = 2;
    vm.configure_fast_paths(VmFastPath::Check);
    input->array_dim = 1;
    CHECK_EQ(invoke(fn, pc), 1u);
    CHECK_EQ(vm.fast_path_stats().runs, 1u);

    auto* cls = lk.find_class("TdGame.TdBotPawn");
    CHECK(cls);
    if (!cls) return;
    auto* bot = vm.new_object(cls, nullptr, {});
    auto* movement = cls->find_prop(names().make("MovementState"));
    auto* walking = cls->find_prop(names().make("bIsWalking"));
    auto* speed = cls->find_prop(names().make("VelocityMagnitude"));
    CHECK(movement && walking && speed);
    if (!movement || !walking || !speed) return;
    for (const char* name : {"WalkingOrStanding", "IsInMeleeMove"}) {
        auto* test = vm.find_function(bot, names().make(name));
        CHECK(test && test->props_size == 4);
        if (!test || test->props_size != 4) return;
        std::array<uint32_t, 768> expected{};
        for (auto mode : {VmFastPath::Off, VmFastPath::Check, VmFastPath::On}) {
            vm.configure_fast_paths(mode);
            for (size_t i = 0; i < expected.size(); ++i) {
                bot->props[movement->offset] = uint8_t(i);
                bool_set(walking, bot->props + walking->offset, i >= 256);
                put_float(bot->props + speed->offset, i >= 512 ? 100000.f : 0.f);
                auto value = invoke(test, bot);
                if (mode == VmFastPath::Off) expected[i] = value;
                else CHECK_EQ(value, expected[i]);
            }
        }
        CHECK_EQ(vm.fast_path_stats().by_body[test->fast_body], expected.size());
    }
    const auto& stats = vm.fast_path_stats();
    uint64_t total = 0;
    for (auto count : stats.by_body) total += count;
    CHECK_EQ(total, 1537u);
    CHECK_EQ(stats.runs, total);
    CHECK_EQ(stats.mismatches, 0u);
}

TEST(vm_loop_and_jumps) {
    TestWorld w(build_world());
    auto p = w.call("SumTo", [](Function* f, uint8_t* b) { put_int(b + f->own_props[0]->offset, 10); });
    CHECK_EQ(ret_int(w, "SumTo", p), 45);
    auto q = w.call("SumTo", [](Function* f, uint8_t* b) { put_int(b + f->own_props[0]->offset, 0); });
    CHECK_EQ(ret_int(w, "SumTo", q), 0);
}

TEST(vm_optional_parameter_default) {
    TestWorld w(build_world());
    auto p = w.call("CallGreet", no_args);
    Function* f = w.fn("CallGreet");
    if (f && f->return_prop) {
        auto* s = reinterpret_cast<ScriptArray*>(p.data() + f->return_prop->offset);
        CHECK(str_get(*s) == "Hi Bob!");
        array_free(*s);
    }
    auto q = w.call("CallGreet2", no_args);
    f = w.fn("CallGreet2");
    if (f && f->return_prop) {
        auto* s = reinterpret_cast<ScriptArray*>(q.data() + f->return_prop->offset);
        CHECK(str_get(*s) == "Hi Bob?");
        array_free(*s);
    }
}

// A native that looks for an argument that is not there must not make the call around it believe that its own optional
// argument is missing: on the PC only an empty argument (0x0113eed0) sets the mark, and each native takes it away.
TEST(vm_native_argument_does_not_become_the_default) {
    for (const bool original : {true, false}) {
        const bool kept = std::exchange(vm_original_code, original);
        TestWorld w(build_world());
        w.vm.register_native("TCore.Thing.Tail", [](Vm& vm, Frame& f, Object*, uint8_t* result) {
            CHECK_EQ(vm.get_int(f), 0);
            vm.finish(f);
            if (result) put_str(result, "?");
        });
        for (const char* name : {"CallGreet3", "CallGreet4"}) {
            auto p = w.call(name, no_args);
            Function* f = w.fn(name);
            CHECK(f && f->return_prop);
            if (!f || !f->return_prop) continue;
            auto* s = reinterpret_cast<ScriptArray*>(p.data() + f->return_prop->offset);
            const std::string said = str_get(*s);
            if (said != "Hi Bob?") std::printf("    %s, original %d: %s\n", name, original, said.c_str());
            CHECK(said == "Hi Bob?");
            array_free(*s);
        }
        vm_original_code = kept;
    }
}

TEST(vm_short_circuit_and) {
    TestWorld w(build_world());
    auto p = w.call("ShortCircuit", no_args);
    CHECK_EQ(ret_int(w, "ShortCircuit", p), 0);
}

TEST(vm_out_parameter) {
    TestWorld w(build_world());
    auto p = w.call("CallBump", no_args);
    CHECK_EQ(ret_int(w, "CallBump", p), 6);
}

TEST(vm_dynamic_array_length_and_element) {
    TestWorld w(build_world());
    auto p = w.call("FillItems", no_args);
    CHECK_EQ(ret_int(w, "FillItems", p), 10);
    auto q = w.call("SumItems", no_args);
    CHECK_EQ(ret_int(w, "SumItems", q), 7);
}

TEST(vm_goto_state_runs_begin_state) {
    TestWorld w(build_world());
    auto p = w.call("Enter", no_args);
    CHECK_EQ(ret_int(w, "Enter", p), 42);
    State* s = w.vm.state_of(w.self).state;
    CHECK(s && names().str(s->name) == "Waiting");
}

TEST(vm_none_context_skips_exact_expression) {
    TestWorld w(build_world());
    auto p = w.call("NullContext", no_args);
    CHECK_EQ(ret_int(w, "NullContext", p), 7);
    bool warned = false;
    for (const auto& l : w.vm.log()) warned |= l.find("Accessed None") != std::string::npos;
    CHECK(warned);
}

TEST(vm_goto_state_from_end_state_preempts_without_recursing) {
    TestWorld w(build_world(RedirectOn::EndState));
    w.vm.goto_state(w.self, names().make("Waiting"), Name{}, false, false);
    CHECK(register_state_redirect(w, [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        vm.finish(f);
        CHECK(vm.state_of(self).ending_state);
        vm.goto_state(self, names().make("Busy"), names().make("Redirected"), false, false);
    }));
    const auto result = w.vm.goto_state_core(w.self, Name{}, false, false);
    CHECK(result == Vm::GotoResult::Preempted);
    const StateFrame& landed = w.vm.state_of(w.self);
    CHECK(landed.state && landed.state->name == names().make("Busy"));
    CHECK(landed.code_offset > 0);
    CHECK(!landed.ending_state);
}

TEST(vm_goto_state_from_begin_state_preserves_the_nested_label) {
    TestWorld w(build_world(RedirectOn::BeginState));
    CHECK(register_state_redirect(w, [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        vm.finish(f);
        const StateFrame& entering = vm.state_of(self);
        CHECK(entering.state && entering.state->name == names().make("Waiting"));
        vm.goto_state(self, names().make("Busy"), names().make("Redirected"), false, false);
    }));
    w.vm.goto_state(w.self, names().make("Waiting"), Name{}, false, false);
    const StateFrame& landed = w.vm.state_of(w.self);
    CHECK(landed.state && landed.state->name == names().make("Busy"));
    CHECK(landed.code_offset > 0);
    if (landed.code_offset <= 0) return;
    w.vm.process_state(w.self, 0.f);
    const Property* counter = w.thing->find_prop(names().make("Counter"));
    int32_t value = 0;
    std::memcpy(&value, w.self->props + counter->offset, sizeof value);
    CHECK_EQ(value, 73);
    CHECK_EQ(landed.code_offset, -1);
}

TEST(vm_goto_state_from_end_state_to_a_same_state_label_does_not_preempt) {
    TestWorld w(build_world(RedirectOn::EndState));
    w.vm.goto_state(w.self, names().make("Waiting"), Name{}, false, false);
    CHECK(register_state_redirect(w, [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        vm.finish(f);
        vm.goto_state(self, names().make("Waiting"), names().make("Resume"), false, false);
        CHECK_EQ(vm.state_of(self).code_offset, 0);
    }));
    const auto result = w.vm.goto_state_core(w.self, names().make("Busy"), false, false);
    CHECK(result == Vm::GotoResult::Success);
    CHECK(w.vm.state_of(w.self).state && w.vm.state_of(w.self).state->name == names().make("Busy"));
}

TEST(vm_goto_state_from_end_state_to_none_does_not_preempt) {
    TestWorld w(build_world(RedirectOn::EndState));
    w.vm.goto_state(w.self, names().make("Waiting"), Name{}, false, false);
    CHECK(register_state_redirect(w, [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        vm.finish(f);
        vm.goto_state(self, Name{}, Name{}, false, false);
        CHECK(vm.state_of(self).state == nullptr);
        CHECK(!vm.state_of(self).state_changed);
    }));
    const auto result = w.vm.goto_state_core(w.self, names().make("Busy"), false, false);
    CHECK(result == Vm::GotoResult::Success);
    CHECK(w.vm.state_of(w.self).state && w.vm.state_of(w.self).state->name == names().make("Busy"));
}

TEST(vm_goto_state_respects_disabled_end_state_probe_even_when_forced) {
    TestWorld w(build_world(RedirectOn::EndState));
    w.vm.goto_state(w.self, names().make("Waiting"), Name{}, false, false);
    CHECK(w.vm.set_lifecycle_probe(w.self, names().make("EndState"), false));
    // The disabled callback would resolve an unregistered RedirectState function.
    const auto result = w.vm.goto_state_core(w.self, names().make("Busy"), true, false);
    CHECK(result == Vm::GotoResult::Success);
}

TEST(vm_state_code_follows_same_node_labels_without_spending_state_transitions) {
    TestWorld w(build_world());
    w.vm.goto_state(w.self, names().make("Busy"), names().make("Hop0"), false, false);
    w.vm.process_state(w.self, 0.f);
    CHECK_EQ(w.vm.state_of(w.self).code_offset, -1);
    const Property* counter = w.thing->find_prop(names().make("Counter"));
    int32_t value = 0;
    std::memcpy(&value, w.self->props + counter->offset, sizeof value);
    CHECK_EQ(value, 73);
}

TEST(vm_goto_state_missing_label_stops_same_state_code_and_latent_action) {
    TestWorld w(build_world());
    w.vm.goto_state(w.self, names().make("Busy"), Name{}, false, false);
    StateFrame& frame = w.vm.state_of(w.self);
    CHECK_EQ(frame.code_offset, 0);
    frame.latent = [](float) { return false; };
    w.vm.goto_state(w.self, names().make("Busy"), names().make("MissingLabel"), false, false);
    CHECK_EQ(frame.code_offset, -1);
    CHECK(!frame.latent);
}

TEST(vm_auto_state_code_with_latent_action) {
    TestWorld w(build_world());
    CHECK(w.vm.register_native("TCore.Thing.LatentWait", [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        vm.finish(f);
        int polls = 0;
        vm.state_of(self).latent = [polls](float) mutable { return ++polls >= 2; };
    }));
    Property* counter = w.thing ? w.thing->find_prop(names().make("Counter")) : nullptr;
    CHECK(counter != nullptr);
    if (!counter) return;
    auto value = [&] { int32_t v; std::memcpy(&v, w.self->props + counter->offset, 4); return v; };
    try {
        w.vm.goto_state(w.self, names().make("Auto"), Name{}, false, false);
        StateFrame& sf = w.vm.state_of(w.self);
        CHECK(sf.state && names().str(sf.state->name) == "Busy");
        CHECK_EQ(sf.code_offset, 0);
        w.vm.process_state(w.self, 0.1f);  // Counter += 1, then LatentWait starts
        CHECK_EQ(value(), 1);
        CHECK(bool(sf.latent));
        w.vm.process_state(w.self, 0.1f);  // first poll: still waiting
        CHECK_EQ(value(), 1);
        w.vm.process_state(w.self, 0.1f);  // second poll ends it; Counter += 10; Stop
        CHECK_EQ(value(), 11);
        CHECK_EQ(sf.code_offset, -1);
        w.vm.process_state(w.self, 0.1f);  // stopped: nothing runs
        CHECK_EQ(value(), 11);
    } catch (const VmError& e) {
        std::printf("    VmError: %s\n", e.message.c_str());
        ++g_failures;
    }
}

// PushState (PC 0x0114eb60) keeps the position after the call: the state goes on
// with its next statement when the pushed one ends, and does not call again.
TEST(vm_state_goes_on_after_the_call_that_pushed_another) {
    static int calls;
    calls = 0;
    TestWorld w(build_world());
    CHECK(w.vm.register_native("TCore.Thing.LatentWait", [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        vm.finish(f);
        if (++calls < 4) vm.push_state(self, names().make("Errand"), Name{});
    }));
    const Property* counter = w.thing->find_prop(names().make("Counter"));
    auto value = [&] { int32_t v; std::memcpy(&v, w.self->props + counter->offset, 4); return v; };
    w.vm.goto_state(w.self, names().make("Busy"), Name{}, false, false);
    StateFrame& sf = w.vm.state_of(w.self);
    w.vm.process_state(w.self, 0.f);
    CHECK_EQ(calls, 1);
    CHECK_EQ(value(), 1);
    CHECK_EQ(sf.stack.size(), size_t(1));
    CHECK(sf.state && names().str(sf.state->name) == "Errand");
    w.vm.pop_state(w.self, false);
    w.vm.process_state(w.self, 0.f);
    CHECK_EQ(calls, 1);
    CHECK_EQ(value(), 11);
    CHECK(sf.stack.empty());
    CHECK_EQ(sf.code_offset, -1);
}

// MoveToTarget of the policemen ends the errand that runs, then pushes a new one.
TEST(vm_state_goes_on_after_an_errand_that_was_replaced) {
    static int calls;
    calls = 0;
    TestWorld w(build_world());
    CHECK(w.vm.register_native("TCore.Thing.LatentWait", [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        vm.finish(f);
        if (++calls < 4) vm.push_state(self, names().make("Errand"), Name{});
    }));
    const Property* counter = w.thing->find_prop(names().make("Counter"));
    auto value = [&] { int32_t v; std::memcpy(&v, w.self->props + counter->offset, 4); return v; };
    w.vm.goto_state(w.self, names().make("Busy"), Name{}, false, false);
    w.vm.process_state(w.self, 0.f);
    w.vm.pop_state(w.self, false);
    w.vm.push_state(w.self, names().make("Errand"), Name{});
    w.vm.process_state(w.self, 0.f);
    CHECK_EQ(calls, 1);
    CHECK_EQ(value(), 1);
    w.vm.pop_state(w.self, true);
    w.vm.process_state(w.self, 0.f);
    CHECK_EQ(calls, 1);
    CHECK_EQ(value(), 11);
}

// A push from outside while the state waits: the wait is over when he comes back.
TEST(vm_state_pushed_during_a_wait_drops_the_wait) {
    TestWorld w(build_world());
    CHECK(w.vm.register_native("TCore.Thing.LatentWait", [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        vm.finish(f);
        vm.state_of(self).latent = [](float) { return false; };
    }));
    const Property* counter = w.thing->find_prop(names().make("Counter"));
    auto value = [&] { int32_t v; std::memcpy(&v, w.self->props + counter->offset, 4); return v; };
    w.vm.goto_state(w.self, names().make("Busy"), Name{}, false, false);
    StateFrame& sf = w.vm.state_of(w.self);
    w.vm.process_state(w.self, 0.f);
    CHECK_EQ(value(), 1);
    CHECK(bool(sf.latent));
    w.vm.push_state(w.self, names().make("Errand"), Name{});
    CHECK(!sf.latent);
    w.vm.process_state(w.self, 0.f);
    CHECK_EQ(value(), 1);
    w.vm.pop_state(w.self, false);
    CHECK(!sf.latent);
    w.vm.process_state(w.self, 0.f);
    CHECK_EQ(value(), 11);
}

// GotoState forgets the states below, so the code starts again at Begin.
TEST(vm_goto_state_over_a_pushed_state_starts_again) {
    static int calls;
    calls = 0;
    TestWorld w(build_world());
    CHECK(w.vm.register_native("TCore.Thing.LatentWait", [](Vm& vm, Frame& f, Object* self, uint8_t*) {
        vm.finish(f);
        if (++calls == 1) vm.push_state(self, names().make("Errand"), Name{});
    }));
    const Property* counter = w.thing->find_prop(names().make("Counter"));
    auto value = [&] { int32_t v; std::memcpy(&v, w.self->props + counter->offset, 4); return v; };
    w.vm.goto_state(w.self, names().make("Busy"), Name{}, false, false);
    w.vm.process_state(w.self, 0.f);
    w.vm.goto_state(w.self, names().make("Busy"), Name{}, true, false);
    CHECK(w.vm.state_of(w.self).stack.empty());
    w.vm.process_state(w.self, 0.f);
    CHECK_EQ(calls, 2);
    CHECK_EQ(value(), 12);
}

TEST(vm_missing_function_raises) {
    TestWorld w(build_world());
    // Calling Boom through a virtual call must raise, not continue silently.
    Function* f = w.fn("ShortCircuit");
    CHECK(f != nullptr);
    bool raised = false;
    try {
        Frame fr;
        fr.object = w.self;
        uint8_t code[] = {EX_VirtualFunction, 0, 0, 0, 0, 0, 0, 0, 0, EX_EndFunctionParms};
        Name boom = names().make("Boom");
        std::memcpy(code + 1, &boom, 8);
        fr.code = code;
        fr.code_size = sizeof code;
        uint8_t r[16] = {};
        w.vm.step(fr, w.self, r);
    } catch (const VmError& e) {
        raised = e.message.find("Boom") != std::string::npos;
    }
    CHECK(raised);
}

// Intrinsic UObject.Class is header-backed even when its serialized slot is
// absent or stale; ordinary class-valued properties still use their storage.
TEST(vm_intrinsic_class_reads_dynamic_header) {
    Fixture x;
    auto& b = x.b;
    int cp = b.import("Core", "Class", x.core, "ClassProperty");
    int thing = b.add_export(0, x.object, 0, "Thing");
    int intrinsic = b.add_export(cp, 0, x.object, "Class");
    x.prop_body(intrinsic, 0, 0, x.object, true);
    int ordinary = b.add_export(cp, 0, thing, "SelectedClass");
    x.prop_body(ordinary, 0, 0, x.object, true);
    x.class_body(x.object, 0, intrinsic);
    x.class_body(thing, x.object, ordinary);
    Linker lk;
    lk.add_package(Package::load("Core", b.build(), nullptr));
    lk.link();
    Vm vm(lk);
    auto* cls = lk.find_class("Core.Thing");
    auto* base = lk.find_class("Core.Object");
    auto* p = static_cast<Property*>(lk.find("Core.Object.Class"));
    auto* other = static_cast<Property*>(lk.find("Core.Thing.SelectedClass"));
    CHECK(cls && base && p && other);
    if (!cls || !base || !p || !other) return;
    Object* obj = vm.new_object(cls, nullptr, names().make("Sample"));
    CHECK(obj && obj->props);
    if (!obj || !obj->props) return;
    auto read = [&](Property* property) {
        uint8_t code[9] = {EX_InstanceVariable};
        uint32_t id = 0;
        for (; id < lk.objects().size() && lk.object(id) != property; ++id) {}
        std::memcpy(code + 1, &id, 4);
        Frame f; f.object = obj; f.code = code; f.code_size = sizeof code;
        Object* result = nullptr;
        vm.step(f, obj, reinterpret_cast<uint8_t*>(&result));
        return result;
    };
    CHECK(read(p) == cls); // fresh zeroed slot
    std::memcpy(obj->props + p->offset, &base, sizeof base);
    CHECK(read(p) == cls); // stale serialized slot cannot shadow the header
    std::memcpy(obj->props + other->offset, &base, sizeof base);
    CHECK(read(other) == base);
    obj->cls = base;
    CHECK(read(p) == base);
    obj->cls = cls;
}

TEST(vm_dynamic_cast_inherited_interface_receiver) {
    Fixture x;
    auto& b = x.b;
    const int base = b.add_export(0, x.object, 0, "Controller");
    const int child = b.add_export(0, base, 0, "Thing");
    const int listener = b.add_export(0, x.object, 0, "Listener");
    const int derived = b.add_export(0, listener, 0, "MoveListener");
    const int other = b.add_export(0, x.object, 0, "Unrelated");
    x.class_body(x.object, 0, 0);
    x.class_body(base, x.object, 0);
    x.class_body(child, base, 0);
    x.class_body(listener, x.object, 0);
    x.class_body(derived, listener, 0);
    x.class_body(other, x.object, 0);
    TestWorld w(b.build());
    auto* controller = w.lk.find_class("TCore.Controller");
    auto* parent = w.lk.find_class("TCore.Listener");
    auto* iface = w.lk.find_class("TCore.MoveListener");
    auto* unrelated = w.lk.find_class("TCore.Unrelated");
    CHECK(controller && parent && iface && unrelated && w.self);
    if (!controller || !parent || !iface || !unrelated || !w.self) return;
    parent->class_flags |= 0x4000;
    iface->class_flags |= 0x4000;
    unrelated->class_flags |= 0x4000;
    auto cast = [&](Class* target) {
        uint8_t code[10] = {EX_DynamicCast};
        uint32_t id = 0;
        while (id < w.lk.objects().size() && w.lk.object(id) != target) ++id;
        std::memcpy(code + 1, &id, sizeof id);
        code[9] = EX_Self;
        Frame frame;
        frame.object = w.self;
        frame.code = code;
        frame.code_size = sizeof code;
        Object* result[2] = {w.self, w.self};
        w.vm.step(frame, w.self, reinterpret_cast<uint8_t*>(result));
        CHECK(result[1] == w.self);
        return result[0];
    };
    CHECK(cast(controller) == w.self);
    CHECK(cast(iface) == nullptr);
    controller->interfaces.emplace_back(nullptr, nullptr);
    controller->interfaces.emplace_back(iface, nullptr);
    CHECK(cast(iface) == w.self);
    CHECK(cast(parent) == w.self);
    CHECK(cast(unrelated) == nullptr);
    CHECK(!w.self->is_a(iface));
}

TEST(vm_intrinsic_name_reads_header_without_property_storage) {
    Fixture x;
    auto& b = x.b;
    int np = b.add_export(x.namep, 0, x.object, "Name");
    x.prop_body(np, 0, 0);
    x.class_body(x.object, 0, np);
    Linker lk;
    lk.add_package(Package::load("Core", b.build(), nullptr));
    lk.link();
    Vm vm(lk);
    auto* p = static_cast<Property*>(lk.find("Core.Object.Name"));
    Object* cls = lk.find_class("Core.Object");
    CHECK(p && cls);
    if (!p || !cls) return;
    CHECK(cls->props == nullptr);
    uint8_t code[9] = {EX_InstanceVariable};
    uint32_t id = 0;
    for (; id < lk.objects().size() && lk.object(id) != p; ++id) {}
    std::memcpy(code + 1, &id, 4);
    Frame f; f.object = cls; f.code = code; f.code_size = sizeof code;
    Name result;
    vm.step(f, cls, reinterpret_cast<uint8_t*>(&result));
    CHECK(result == cls->name);
}

TEST(vm_new_reads_string_name_and_omitted_name) {
    TestWorld w(build_world());
    CHECK(w.thing && w.self);
    if (!w.thing || !w.self) return;
    uint32_t cls_id = 0;
    while (cls_id < w.lk.objects().size() && w.lk.object(cls_id) != w.thing) ++cls_id;
    CHECK(cls_id < w.lk.objects().size());

    auto allocate = [&](std::initializer_list<uint8_t> name_expr) -> Object* {
        std::vector<uint8_t> code{EX_New, EX_Self};
        code.insert(code.end(), name_expr);
        code.insert(code.end(), {EX_Nothing, EX_ObjectConst});
        const auto operand = code.size();
        code.resize(operand + Linker::kScriptPtrSize);
        std::memcpy(code.data() + operand, &cls_id, sizeof cls_id);
        Frame f;
        f.object = w.self;
        f.code = code.data();
        f.code_size = int32_t(code.size());
        Object* instance = nullptr;
        w.vm.step(f, w.self, reinterpret_cast<uint8_t*>(&instance));
        CHECK_EQ(f.ip, f.code_size);
        CHECK(instance && instance->cls == w.thing && instance->outer == w.self);
        return instance;
    };
    auto* named = allocate({EX_StringConst, 'M', 'o', 'v', 'e', '_', '7', 0});
    CHECK(named && named->name == names().make("Move", 8));
    auto* default_name = allocate({EX_Nothing});
    CHECK(default_name && default_name->name.none());
}

// The Vita gate-3 crash (W1 fight f1936): EX_New evaluated its string name
// operand ("Cone") into an 8-byte Name local. str_set treated that slot as a
// ScriptArray and read its capacity from the stack word after it; on the Vita
// that word was a stale stack pointer (negative as int32), so array_resize
// memset ~2 GiB at a wrapped address. Before the fix the Name came back as the
// low/high halves of the heap pointer, so these checks fail on any host.
TEST(vm_new_name_operand_without_outer_matches_the_crash_tape) {
    TestWorld w(build_world());
    CHECK(w.thing != nullptr);
    if (!w.thing) return;
    uint32_t cls_id = 0;
    while (cls_id < w.lk.objects().size() && w.lk.object(cls_id) != w.thing) ++cls_id;
    CHECK(cls_id < w.lk.objects().size());
    auto allocate = [&](const std::string& text) -> Object* {
        std::vector<uint8_t> code{EX_New, EX_Nothing, EX_StringConst};
        code.insert(code.end(), text.begin(), text.end());
        code.insert(code.end(), {0, EX_Nothing, EX_ObjectConst});
        const auto operand = code.size();
        code.resize(operand + Linker::kScriptPtrSize);
        std::memcpy(code.data() + operand, &cls_id, sizeof cls_id);
        Frame f;
        f.object = w.self;
        f.code = code.data();
        f.code_size = int32_t(code.size());
        Object* instance = nullptr;
        w.vm.step(f, w.self, reinterpret_cast<uint8_t*>(&instance));
        CHECK_EQ(f.ip, f.code_size);
        CHECK(instance && instance->cls == w.thing && instance->outer == nullptr);
        return instance;
    };
    auto* cone = allocate("Cone");
    CHECK(cone && cone->name == names().make("Cone"));
    auto* fresh = allocate("Fresh_2");
    CHECK(fresh && fresh->name == names().make("Fresh", 3));
    // Longer than both a Name and a ScriptArray, so the old path regrew the
    // overlaid "array" past the slot.
    auto* pawn = allocate("AliceGameDoomGeneralPawn_47");
    CHECK(pawn && pawn->name == names().make("AliceGameDoomGeneralPawn", 48));
}

TEST(vm_tick_cache_state_override_and_goto_state) {
    TestWorld w(build_world());
    const Name tick = names().make("Tick");
    w.thing->funcs[name_key(tick)] = w.fn("AddOne");
    auto base = w.vm.tick_target(w.self);
    CHECK(base.fn == w.fn("AddOne"));
    CHECK(!base.empty);
    w.vm.goto_state(w.self, names().make("Waiting"), Name{}, false, false);
    State* state = w.vm.state_of(w.self).state;
    CHECK(state != nullptr);
    Function* override = w.vm.find_function(w.self, names().make("BeginState"));
    state->funcs[name_key(tick)] = override;
    CHECK(w.vm.tick_target(w.self).fn == override);
    uint8_t parms[16]{};
    w.vm.call(w.self, w.vm.tick_target(w.self).fn, parms);
    auto* counter = w.thing->find_prop(names().make("Counter"));
    int32_t value = 0;
    std::memcpy(&value, w.self->props + counter->offset, 4);
    CHECK_EQ(value, 42);
    w.vm.goto_state(w.self, Name{}, Name{}, false, false);
    CHECK(w.vm.tick_target(w.self).fn == base.fn);
    w.vm.goto_state(w.self, names().make("Waiting"), Name{}, false, false);
    CHECK(w.vm.tick_target(w.self).fn == override);
}

TEST(vm_tick_cache_class_override_executes_script) {
    TestWorld w(build_world());
    const auto key = name_key(names().make("Tick"));
    CHECK(w.vm.tick_target(w.self).fn == nullptr);
    Class derived;
    derived.kind = ObjKind::Class;
    derived.super = w.thing;
    derived.funcs[key] = w.fn("AddOne");
    w.self->cls = &derived;
    auto target = w.vm.tick_target(w.self);
    CHECK(target.fn == w.fn("AddOne"));
    CHECK(!target.empty);
    uint8_t parms[16]{};
    put_int(parms + target.fn->own_props[0]->offset, 41);
    w.vm.call(w.self, target.fn, parms);
    int32_t value = 0;
    std::memcpy(&value, parms + target.fn->return_prop->offset, 4);
    CHECK_EQ(value, 42);
    w.self->cls = w.thing;
    CHECK(w.vm.tick_target(w.self).fn == nullptr);
}

TEST(vm_tick_empty_body_requires_exact_signature) {
    Linker lk;
    Vm vm(lk);
    Class cls;
    Object self;
    self.cls = &cls;
    Function tick;
    Property dt;
    dt.pk = PropKind::Float;
    dt.prop_flags = CPF_Parm;
    dt.array_dim = 1;
    tick.own_props = {&dt};
    tick.props_size = 4;
    tick.script = {EX_Return, EX_Nothing, EX_EndOfScript};
    cls.funcs[name_key(names().make("Tick"))] = &tick;
    CHECK(vm.tick_target(&self).empty);
    // A separate VM models immutable linked metadata with an out parameter.
    Vm other(lk);
    dt.prop_flags |= CPF_OutParm;
    CHECK(!other.tick_target(&self).empty);
    Vm native(lk);
    dt.prop_flags = CPF_Parm;
    tick.func_flags = FUNC_Native;
    CHECK(!native.tick_target(&self).empty);
}

TEST(vm_direct_state_is_scoped_to_its_owner) {
    Linker lk;
    Vm first(lk);
    Object actor;
    first.state_of(&actor).epoch = 3;
    {
        Vm second(lk);
        CHECK(second.current_state_frame(&actor) == nullptr);
        second.state_of(&actor).epoch = 9;
        CHECK_EQ(first.current_state_frame(&actor)->epoch, 3u);
        CHECK_EQ(second.current_state_frame(&actor)->epoch, 9u);

        Object temporary;
        second.state_of(&temporary).epoch = 1;
    }
    CHECK_EQ(first.current_state_frame(&actor)->epoch, 3u);
}

TEST(vm_native_iterator_skips_body_on_none_receiver) {
    TestWorld w(build_world());
    int iterations = 0;
    CHECK(w.vm.register_native("TCore.Object.Add_IntInt", [](Vm& vm, Frame& f, Object*, uint8_t*) {
        vm.finish(f);
        int remaining = 1;
        vm.iterate(f, [&]() { return remaining-- > 0; });
    }));
    CHECK(w.vm.register_native("TCore.Object.Less_IntInt", [](Vm& vm, Frame& f, Object*, uint8_t*) {
        vm.finish(f);
        ++*reinterpret_cast<int*>(f.locals);
    }));

    // Like KillAllPawns, the loop end word starts with 0x34 in memory on a
    // little-endian host. That byte is an operand, even when the call is skipped.
    std::vector<uint8_t> code(0x36, EX_Nothing);
    code[0] = EX_Iterator;
    code[1] = EX_Context;
    const uint16_t context_skip = 2;
    std::memcpy(code.data() + 3, &context_skip, sizeof context_skip);
    std::memset(code.data() + 5, 0, Linker::kScriptPtrSize + 1);
    code[14] = 146;
    code[15] = EX_EndFunctionParms;
    const uint16_t loop_end = 0x34;
    std::memcpy(code.data() + 16, &loop_end, sizeof loop_end);
    code[18] = 150;
    code[19] = EX_EndFunctionParms;
    code[0x33] = EX_IteratorNext;
    code[0x34] = EX_IteratorPop;
    code[0x35] = EX_IntOne;

    Frame frame;
    frame.object = w.self;
    frame.code = code.data();
    frame.code_size = int32_t(code.size());
    frame.locals = reinterpret_cast<uint8_t*>(&iterations);
    code[2] = EX_NoObject;
    w.vm.step(frame, w.self, nullptr);
    CHECK_EQ(frame.ip, 0x35);
    CHECK_EQ(iterations, 0);
    int32_t result = 0;
    w.vm.step(frame, w.self, reinterpret_cast<uint8_t*>(&result));
    CHECK_EQ(result, 1);

    code[2] = EX_Self;
    frame.ip = 0;
    w.vm.step(frame, w.self, nullptr);
    CHECK_EQ(frame.ip, 0x35);
    CHECK_EQ(iterations, 1);
}

TEST(vm_instance_variable_bounds_checked_against_props_size) {
    TestWorld w(build_world());
    Property* x_prop = w.thing->find_prop(names().make("Counter"));
    CHECK(x_prop != nullptr);
    if (!x_prop) return;

    // A mismatched object with smaller storage (e.g. a native-only class with
    // props_size == 0) must not read or write past its buffer.
    Class empty_cls;
    empty_cls.kind = ObjKind::Class;
    empty_cls.props_size = 0;
    Object tiny;
    tiny.cls = &empty_cls;
    uint8_t single_byte = 0x5Au;
    tiny.props = &single_byte;
    tiny.props_size = 0;

    std::vector<uint8_t> read_code(1 + Linker::kScriptPtrSize, 0);
    read_code[0] = EX_InstanceVariable;
    const uint32_t id = x_prop->id;
    std::memcpy(read_code.data() + 1, &id, sizeof id);

    Frame frame;
    frame.object = &tiny;
    frame.code = read_code.data();
    frame.code_size = int32_t(read_code.size());
    int32_t out = 0x12345678;
    w.vm.step(frame, &tiny, reinterpret_cast<uint8_t*>(&out));
    CHECK_EQ(out, 0);
    CHECK(w.vm.prop_addr == nullptr);

    // An out-of-bounds assignment must discard the RHS without corrupting storage.
    std::vector<uint8_t> let_code;
    let_code.push_back(EX_Let);
    let_code.push_back(EX_InstanceVariable);
    let_code.resize(let_code.size() + Linker::kScriptPtrSize, 0);
    std::memcpy(let_code.data() + 2, &id, sizeof id);
    let_code.push_back(EX_IntOne);
    frame.ip = 0;
    frame.code = let_code.data();
    frame.code_size = int32_t(let_code.size());
    w.vm.step(frame, &tiny, nullptr);
    CHECK_EQ(single_byte, uint8_t(0x5Au));
}

TEST(vm_copy_var_deep_copies_nontrivial_struct) {
    Fixture f;
    int32_t sstruct_cls = f.b.import("Core", "Class", f.core, "ScriptStruct");
    int32_t structp = f.b.import("Core", "Class", f.core, "StructProperty");
    int32_t s_exp = f.b.add_export(sstruct_cls, 0, f.object, "Pair");
    int32_t s_str = f.b.add_export(f.strp, 0, s_exp, "Label");
    f.prop_body(s_str, 0, 0);
    {
        Bytes& c = f.b.body(s_exp);
        c.i32(0);
        f.b.put_name(c, "None");
        c.i32(0).i32(0).i32(s_str).i32(0).i32(0).u32(0);
    }
    int32_t thing = f.b.add_export(0, 0, 0, "Thing");
    int32_t fn = f.b.add_export(f.fn_class, 0, thing, "CopyStruct");
    int32_t p_a = f.b.add_export(structp, 0, fn, "A");
    int32_t p_b = f.b.add_export(structp, 0, fn, "B");
    f.prop_body(p_a, p_b, 0, s_exp, true);
    f.prop_body(p_b, 0, 0, s_exp, true);
    Asm code(f.b);
    // B = A; A = A; (exercises both non-trivial struct copy and self-copy)
    code.t(EX_Let).local(p_b).local(p_a);
    code.t(EX_Let).local(p_a).local(p_a);
    code.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
    f.func_body(fn, p_a, &code, FUNC_Defined);
    f.class_body(f.object, 0, 0);
    f.class_body(thing, f.object, fn);

    TestWorld tw(f.b.build());
    Function* copy_fn = tw.fn("CopyStruct");
    CHECK(copy_fn != nullptr);
    if (!copy_fn) return;
    Property* pa = copy_fn->find_prop(names().make("A"));
    Property* pb = copy_fn->find_prop(names().make("B"));
    CHECK(pa && pb);
    if (!pa || !pb) return;
    auto* ss = static_cast<ScriptStruct*>(prop_struct_type(pa));
    CHECK(ss && !ss->trivial_copy);

    std::vector<uint8_t> locals(size_t(copy_fn->props_size), 0);
    auto* arr_a = reinterpret_cast<ScriptArray*>(locals.data() + pa->offset);
    auto* arr_b = reinterpret_cast<ScriptArray*>(locals.data() + pb->offset);
    str_set(*arr_a, "runner-vision");
    str_set(*arr_b, "old-value");

    Frame sf;
    sf.node = copy_fn;
    sf.object = tw.self;
    sf.code = copy_fn->script.data();
    sf.code_size = int32_t(copy_fn->script.size());
    sf.locals = locals.data();
    tw.vm.step(sf, tw.self, nullptr);
    tw.vm.step(sf, tw.self, nullptr);

    CHECK(str_get(*arr_a) == "runner-vision");
    CHECK(str_get(*arr_b) == "runner-vision");
    CHECK(arr_a->data != nullptr && arr_b->data != nullptr && arr_a->data != arr_b->data);

    str_set(*arr_a, "mutated");
    CHECK(str_get(*arr_b) == "runner-vision");

    prop_destroy(pa, locals.data() + pa->offset);
    prop_destroy(pb, locals.data() + pb->offset);
}

// A list grows when the script writes a whole element behind its end. Under a member, list[i].X, it never does, read or
// written: the PC marks the element there (0x0113FC87) and the list asks the mark (0x0114B30D).
TEST(vm_member_of_a_missing_element_leaves_the_list_as_it_is) {
    Fixture x;
    PkgBuilder& b = x.b;
    const int32_t script_struct = b.import("Core", "Class", x.core, "ScriptStruct");
    const int32_t structp = b.import("Core", "Class", x.core, "StructProperty");
    const int32_t pair = b.add_export(script_struct, 0, x.object, "Pair");
    const int32_t px = b.add_export(x.intp, 0, pair, "X"), label = b.add_export(x.strp, 0, pair, "Label");
    x.prop_body(px, label, 0);
    x.prop_body(label, 0, 0);
    Bytes& c = b.body(pair);
    c.i32(0);
    b.put_name(c, "None");
    c.i32(0).i32(0).i32(px).i32(0).i32(0).u32(0);
    const int32_t n_inc = x.native("AddAdd_PreInt", 163, {{x.intp, OUT}, {x.intp, RET}}, x.object);
    x.class_body(x.object, 0, n_inc);

    const int32_t thing = b.add_export(0, x.object, 0, "Thing");
    const int32_t pairs = b.add_export(x.arrp, 0, thing, "Pairs"), pairs_in = b.add_export(structp, 0, pairs, "Pairs");
    const int32_t numbers = b.add_export(x.arrp, 0, thing, "Numbers"), numbers_in = b.add_export(x.intp, 0, numbers, "Numbers");
    const int32_t text = b.add_export(x.strp, 0, thing, "Text");
    x.prop_body(pairs, numbers, 0, pairs_in, true);
    x.prop_body(pairs_in, 0, 0, pair, true);
    x.prop_body(numbers, text, 0, numbers_in, true);
    x.prop_body(numbers_in, 0, 0);
    x.prop_body(text, 0, 0);
    int32_t next = pairs;
    // int Name() { code }
    const auto define = [&](const char* name, auto code) {
        const int32_t fn = b.add_export(x.fn_class, 0, thing, name);
        const int32_t value = b.add_export(x.intp, 0, fn, "ReturnValue");
        Asm s(b);
        code(s);
        s.t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.prop_body(value, 0, RET);
        x.func_body(fn, value, &s, FUNC_Defined, 0, next);
        next = fn;
    };
    const auto member = [&](Asm& s, int32_t field) -> Asm& { return s.t(EX_StructMember).obj(field).obj(pair).t(0).t(0); };
    define("ReadNumber", [&](Asm& s) { member(s.t(EX_Return), px).t(EX_DynArrayElement).byte_int(2).inst(pairs); });
    define("ReadText", [&](Asm& s) {
        member(s.t(EX_Let).inst(text), label).t(EX_DynArrayElement).byte_int(2).inst(pairs);
        s.t(EX_Return).byte_int(0);
    });
    define("WriteNumber", [&](Asm& s) {
        member(s.t(EX_Let), px).t(EX_DynArrayElement).byte_int(2).inst(pairs).byte_int(5);
        s.t(EX_Return).byte_int(0);
    });
    // Pairs[++Numbers[1]].X: the list of the index does not grow either.
    define("ReadThroughIndex", [&](Asm& s) {
        member(s.t(EX_Return), px).t(EX_DynArrayElement).t(163).t(EX_DynArrayElement).t(EX_IntOne).inst(numbers)
            .t(EX_EndFunctionParms).inst(pairs);
    });
    // Numbers[Pairs[0].X] = 7: the mark is gone after the member.
    define("WriteWhole", [&](Asm& s) {
        member(s.t(EX_Let).t(EX_DynArrayElement), px).t(EX_DynArrayElement).t(EX_IntZero).inst(pairs).inst(numbers).byte_int(7);
        s.t(EX_Return).byte_int(0);
    });
    // Pairs[2] = nothing at all: the list grows and the element stays as it was made.
    define("Grow", [&](Asm& s) { s.t(EX_Let).t(EX_DynArrayElement).byte_int(2).inst(pairs).t(EX_Nothing).t(EX_Return).byte_int(0); });
    x.class_body(thing, x.object, next);
    const auto bytes = b.build();

    for (const VmCode mode : {VmCode::Original, VmCode::Decoded}) {
        TestWorld w(bytes);
        w.vm.configure_code(mode);
        CHECK(w.thing && w.self);
        if (!w.thing || !w.self) return;
        const auto list = [&](const char* name) -> ScriptArray& {
            return *reinterpret_cast<ScriptArray*>(w.self->props + w.thing->find_prop(names().make(name))->offset);
        };
        const auto run = [&](const char* name) { return ret_int(w, name, w.call(name, [](Function*, uint8_t*) {})); };
        auto* inner = prop_inner(w.thing->find_prop(names().make("Pairs")));
        auto* type = static_cast<ScriptStruct*>(prop_struct_type(inner));
        type->defaults.assign(size_t(inner->elem_size), 0);
        *reinterpret_cast<int32_t*>(type->defaults.data() + type->find_prop(names().make("X"))->offset) = 9;
        for (int round = 0; round < 40; ++round) {  // the decoded code starts after some calls
            for (const char* name : {"ReadNumber", "ReadText", "WriteNumber", "ReadThroughIndex"}) {
                const size_t log = w.vm.log().size();
                CHECK_EQ(run(name), 0);
                CHECK_EQ(list("Pairs").num, 0);
                CHECK_EQ(list("Numbers").num, 0);
                CHECK(w.vm.log().size() > log);  // the game writes a line as well
            }
            run("WriteWhole");
            CHECK_EQ(list("Pairs").num, 0);
            CHECK_EQ(list("Numbers").num, 1);
            if (list("Numbers").num == 1) CHECK_EQ(*static_cast<int32_t*>(list("Numbers").data), 7);
            list("Numbers").num = 0;
            // The new elements get the defaults of their struct, the one that was asked for stays at zero.
            run("Grow");
            CHECK_EQ(list("Pairs").num, 3);
            for (int n = 0; n < list("Pairs").num; ++n)
                CHECK_EQ(*reinterpret_cast<int32_t*>(static_cast<uint8_t*>(list("Pairs").data) + n * inner->elem_size + type->find_prop(names().make("X"))->offset), n < 2 ? 9 : 0);
            list("Pairs").num = 0;
        }
        if (mode == VmCode::Decoded) CHECK(w.vm.decoded_stats().scripts >= 5u);
    }
}

// The walker's events on the console layout, for the operands that carry
// offsets. Expected offsets are counted by hand from the byte streams.
TEST(script_walker_reports_offsets) {
    auto walk = [](const std::vector<uint8_t>& code, std::string* err = nullptr) {
        std::string log;
        ScriptVisitor v;
        v.on_branch = [&](int32_t at, int64_t target, int32_t expected) {
            log += "b" + std::to_string(at) + ">" + std::to_string(target) + "/" + std::to_string(expected) + " ";
        };
        v.on_context = [&](int32_t at, uint16_t skip, int32_t start, int32_t end, uint8_t sub) {
            log += "c" + std::to_string(at) + " " + std::to_string(skip) + " " + std::to_string(start) + "-" +
                   std::to_string(end) + " " + tok_name(sub) + " ";
        };
        v.on_native = [&](int32_t at, int index) {
            log += "n" + std::to_string(at) + "=" + std::to_string(index) + " ";
        };
        return walk_script(code, v, err) ? log : "failed";
    };
    CHECK(walk({EX_Jump, 9, 0}) == "b0>9/-1 ");
    // The skip counts from its operand and ends past the native's terminator.
    CHECK(walk({130, EX_True, EX_Skip, 2, 0, EX_False, EX_EndFunctionParms}) == "n0=130 b2>7/7 ");
    CHECK(walk({EX_DefaultParmValue, 2, 0, EX_IntOne, EX_EndParmValue}) == "b0>5/5 ");
    // The first distance excludes the second distance word.
    CHECK(walk({EX_Conditional, EX_True, 1, 0, EX_IntOne, 1, 0, EX_IntZero}) == "b0>7/7 b0>8/8 ");
    // Console contexts store an object and a byte after the distance.
    CHECK(walk({EX_Context, EX_Self, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, EX_IntOne}) == "c0 1 13-14 IntOne ");
    CHECK(walk({EX_DynArrayFind, EX_Self, 2, 0, EX_IntOne, EX_EndFunctionParms}) == "b0>6/6 ");
    CHECK(walk({EX_Case, 0xFF, 0xFF, EX_Case, 8, 0, EX_IntOne}) == "b3>8/-1 ");
    CHECK(walk({0x61, 5, EX_EndFunctionParms}) == "n0=261 ");

    std::string err;
    CHECK(walk({0x5B}, &err) == "failed");
    CHECK(err == "unknown token 0x5B at 0");
    err.clear();
    CHECK(walk({EX_Let, EX_IntOne}, &err) == "failed");
    CHECK(err == "read past end of bytecode");
    err.clear();
    CHECK(walk(std::vector<uint8_t>(600, EX_Return), &err) == "failed");
    CHECK(err == "expression nesting too deep");
}

// Base has the natives Size() and Kind(). Thing declares both again, with an entry of its own, and Late declares them
// once more; between them Middle has a script body for Kind().
TEST(vm_a_native_declared_again_uses_the_one_of_the_parent) {
    Fixture x;
    PkgBuilder& b = x.b;
    const int32_t base = b.add_export(0, x.object, 0, "Base"), thing = b.add_export(0, base, 0, "Thing"),
                  middle = b.add_export(0, thing, 0, "Middle"), late = b.add_export(0, middle, 0, "Late");
    x.class_body(x.object, 0, 0);
    int32_t super = x.object;
    for (const int32_t cls : {base, thing, middle, late}) {
        int32_t next = 0;
        for (const char* name : {"Size", "Kind"}) {
            const bool script = cls == middle;
            if (script && std::string(name) == "Size") continue;
            const int32_t fn = b.add_export(x.fn_class, 0, cls, name), r = b.add_export(x.intp, 0, fn, "ReturnValue");
            x.prop_body(r, 0, RET);
            Asm s(b);
            s.t(EX_Return).byte_int(3).t(EX_EndOfScript);
            x.func_body(fn, r, script ? &s : nullptr, script ? FUNC_Defined : FUNC_Native, 0, next);
            next = fn;
        }
        x.class_body(cls, super, next);
        super = cls;
    }
    TestWorld w(b.build());
    CHECK(w.self);
    if (!w.self) return;
    const NativeFn seven = [](Vm& vm, Frame& f, Object*, uint8_t* result) { vm.finish(f); put_int(result, 7); };
    const NativeFn nine = [](Vm& vm, Frame& f, Object*, uint8_t* result) { vm.finish(f); put_int(result, 9); };
    const auto answer = [&](const char* cls, const char* name) {
        auto* c = w.lk.find_class(std::string("TCore.") + cls);
        auto* f = c ? w.lk.find_function(c, names().make(name)) : nullptr;
        if (!f) return -2;
        std::vector<uint8_t> parms(size_t(std::max(f->props_size, 16)), 0);
        try { w.vm.call(w.vm.new_object(c, nullptr, names().make("It")), f, parms.data()); } catch (const VmError&) { return -1; }
        return int(mem_i32(parms.data() + f->return_prop->offset));
    };
    CHECK_EQ(answer("Thing", "Size"), -1);
    CHECK(w.vm.register_native("TCore.Base.Size", seven) && w.vm.register_native("TCore.Base.Kind", seven));
    CHECK_EQ(answer("Base", "Size"), 7);
    CHECK_EQ(answer("Thing", "Size"), 7);
    CHECK_EQ(answer("Late", "Size"), 7);
    // The nearest class that declares it has a script body: nothing to take over.
    CHECK_EQ(answer("Middle", "Kind"), 3);
    CHECK_EQ(answer("Late", "Kind"), -1);
    // Its own registration goes first, and one that is taken away stays away.
    CHECK(w.vm.register_native("TCore.Thing.Size", nine));
    CHECK_EQ(answer("Base", "Size"), 7);
    CHECK_EQ(answer("Late", "Size"), 9);
    CHECK(w.vm.register_native("TCore.Thing.Size", nullptr));
    CHECK_EQ(answer("Thing", "Size"), -1);
}

namespace {

// Thing has two natives that nobody registers, Ask(int A, out int B) and the latent Wait().
std::vector<uint8_t> build_absent() {
    Fixture x;
    PkgBuilder& b = x.b;
    const int32_t thing = b.add_export(0, x.object, 0, "Thing");
    const int32_t n_add = x.native("Add_IntInt", 146, {{x.intp, PARM}, {x.intp, PARM}, {x.intp, RET}}, x.object);
    const int32_t n_inc = x.native("AddAdd_PreInt", 163, {{x.intp, OUT}, {x.intp, RET}}, x.object, n_add);
    x.class_body(x.object, 0, n_inc);
    const int32_t counter = b.add_export(x.intp, 0, thing, "Counter");
    x.prop_body(counter, 0, 0);
    int32_t next = counter;
    const int32_t ask = b.add_export(x.fn_class, 0, thing, "Ask"), wait = b.add_export(x.fn_class, 0, thing, "Wait");
    {
        const int32_t a = b.add_export(x.intp, 0, ask, "A"), o = b.add_export(x.intp, 0, ask, "B"),
                      r = b.add_export(x.intp, 0, ask, "ReturnValue");
        x.prop_body(a, o, PARM);
        x.prop_body(o, r, OUT);
        x.prop_body(r, 0, RET);
        x.func_body(ask, a, nullptr, FUNC_Native | FUNC_Final | FUNC_HasOutParms, 0, next);
        x.func_body(wait, 0, nullptr, FUNC_Native | FUNC_Final | FUNC_Latent, 0, ask);
        next = wait;
    }
    const auto count = [&](Asm& s, uint8_t by) {
        s.t(EX_Let).inst(counter).t(146).inst(counter).byte_int(by).t(EX_EndFunctionParms);
    };
    // Once() { V = 7; V = Ask(++Counter, V) + V; return V; }: the argument runs, V keeps its 7.
    // Until() { do { ++Counter; } until (Ask(1, V)); return V; }
    for (const bool loop : {false, true}) {
        const int32_t fn = b.add_export(x.fn_class, 0, thing, loop ? "Until" : "Once");
        const int32_t v = b.add_export(x.intp, 0, fn, "V"), r = b.add_export(x.intp, 0, fn, "ReturnValue");
        x.prop_body(v, r, 0);
        x.prop_body(r, 0, RET);
        Asm s(b);
        if (loop) {
            count(s, 1);
            s.t(EX_JumpIfNot).u16(0).t(EX_FinalFunction).obj(ask).t(EX_IntOne).local(v).t(EX_EndFunctionParms);
        } else {
            s.t(EX_Let).local(v).byte_int(7);
            s.t(EX_Let).local(v).t(146).t(EX_FinalFunction).obj(ask).t(163).inst(counter).t(EX_EndFunctionParms).local(v)
                .t(EX_EndFunctionParms).local(v).t(EX_EndFunctionParms);
        }
        s.t(EX_Return).local(v).t(EX_Return).t(EX_Nothing).t(EX_EndOfScript);
        x.func_body(fn, v, &s, FUNC_Defined, 0, next);
        next = fn;
    }
    // state Latent { Begin: ++Counter; Wait(); Counter += 10; goto Begin; }
    // state Polls { Begin: ++Counter; until (Ask(1, Counter)) goto Begin; }
    for (const bool latent : {true, false}) {
        const int32_t state = b.add_export(x.state_class, 0, thing, latent ? "Latent" : "Polls");
        Asm s(b);
        count(s, 1);
        if (latent) {
            s.t(EX_FinalFunction).obj(wait).t(EX_EndFunctionParms);
            count(s, 10);
            s.t(EX_Jump).u16(0);
        } else {
            s.t(EX_JumpIfNot).u16(0).t(EX_FinalFunction).obj(ask).t(EX_IntOne).inst(counter).t(EX_EndFunctionParms);
        }
        s.t(EX_Stop);
        while ((s.mem + 1) % 4 != 0) s.t(EX_Nothing);
        s.t(EX_LabelTable);
        const int32_t table = s.mem;
        s.name("Begin").i32(0).name("None").i32(0xFFFF);
        Bytes& c = b.body(state);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(next).i32(0);
        c.i32(s.mem).i32(int32_t(s.code.size())).raw(s.code);
        c.u64(0).u64(0).u16(uint16_t(table)).u32(0).i32(0);
        next = state;
    }
    x.class_body(thing, x.object, next);
    return b.build();
}

}  // namespace

// The program of the player goes on without a native that is not here. Every test and tool stops.
TEST(vm_a_missing_native_stops_the_script_only_when_strict) {
    for (const VmCode mode : {VmCode::Original, VmCode::Decoded}) {
        TestWorld w(build_absent());
        w.vm.configure_code(mode);
        CHECK(w.self && w.vm.strict());
        if (!w.self) return;
        auto* field = w.thing->find_prop(names().make("Counter"));
        const auto counter = [&] { int32_t v; std::memcpy(&v, w.self->props + field->offset, 4); return v; };
        const auto error = [&](const char* name) -> std::string {
            Function* f = w.fn(name);
            std::vector<uint8_t> parms(64, 0);
            try { w.vm.call(w.self, f, parms.data()); } catch (const VmError& e) { return e.message; }
            return "";
        };
        CHECK(error("Once").rfind("native not implemented: TCore.Thing.Ask", 0) == 0);
        CHECK_EQ(counter(), 0);
        w.vm.goto_state(w.self, names().make("Latent"), Name{}, false, false);
        bool stopped = false;
        try { w.vm.process_state(w.self, .1f); } catch (const VmError&) { stopped = true; }
        CHECK(stopped && w.vm.missing_natives().size() == 2);

        w.vm.set_strict(false);
        // Many rounds: the code of a script is decoded after its first calls.
        for (int i = 1; i <= 40; ++i) {
            w.vm.now = i;
            const int before = counter();
            CHECK_EQ(ret_int(w, "Once", w.call("Once", [](Function*, uint8_t*) {})), 7);
            CHECK_EQ(counter(), before + 1);
        }
        // Called by the game itself, as a timer does.
        std::vector<uint8_t> parms(size_t(w.fn("Ask")->props_size), 0);
        put_int(parms.data() + w.fn("Ask")->own_props[1]->offset, 5);
        put_int(parms.data() + w.fn("Ask")->return_prop->offset, 9);
        w.vm.call(w.self, w.fn("Ask"), parms.data(), true);
        CHECK_EQ(mem_i32(parms.data() + w.fn("Ask")->own_props[1]->offset), 5);
        CHECK_EQ(mem_i32(parms.data() + w.fn("Ask")->return_prop->offset), 0);

        // A loop that waits for the answer ends with an error, and the next call starts afresh.
        for (int i = 0; i < 2; ++i) {
            w.vm.now = 100 + i;
            const int before = counter();
            CHECK(error("Until").rfind("the script waits for TCore.Thing.Ask", 0) == 0);
            CHECK_EQ(counter(), before + Vm::kAbsentCalls + 1);
        }

        // State code goes on, one tick later each time, and never holds the tick.
        for (const bool latent : {true, false}) {
            w.vm.goto_state(w.self, names().make(latent ? "Latent" : "Polls"), Name{}, false, false);
            const int before = counter();
            for (int i = 0; i < 50; ++i) {
                w.vm.now += .1;
                w.vm.process_state(w.self, .1f);
                CHECK_EQ(counter(), before + i * (latent ? 11 : 1) + 1);
            }
            CHECK(w.vm.state_of(w.self).code_offset >= 0);
        }
        CHECK_EQ(w.vm.missing_natives().size(), size_t(2));
    }
}
