#include "script.h"

#include <cstdio>
#include <cstring>

#include "linker.h"
#include "package.h"

namespace amr {

int script_ptr_size(const Struct* node) {
    return node && node->package && node->package->summary().is_me() ? 4 : Linker::kScriptPtrSize;
}

namespace {

// The bytecode grammar, one row per opcode, indexed by token value: display
// name, then the operands that follow the token in the stream.
//   e  nested expression         a  arguments, closed by EndFunctionParms
//   o  object reference          n  name
//   1  2  4  f                   u8, u16, i32, f32
//   F  final function reference  V  virtual function name
//   s  u                         zero-terminated string, 8 or 16 bit units
//   j  branch to a stored offset
//   (  skip distance, counted from the byte after it
//   )  end of the range that the skip covers
//   >  as `)`, plus the terminator of the enclosing native call
//   C  context   ?  conditional   K  switch case   L  label table
// The PC layout has its own column where it differs. A row without operands
// is not a token of either game.
struct Opcode {
    const char* name;
    const char* operands = nullptr;
    const char* pc_operands = nullptr;
};

constexpr Opcode kOpcodes[] = {
    /* 00 */ {"LocalVariable", "o"},
    /* 01 */ {"InstanceVariable", "o"},
    /* 02 */ {"DefaultVariable", "o"},
    /* 03 */ {"StateVariable", "o"},
    /* 04 */ {"Return", "e"},
    /* 05 */ {"Switch", "o1e", "2e"},
    /* 06 */ {"Jump", "j"},
    /* 07 */ {"JumpIfNot", "je"},
    /* 08 */ {"Stop", ""},
    /* 09 */ {"Assert", "21e"},
    /* 0A */ {"Case", "K"},
    /* 0B */ {"Nothing", ""},
    /* 0C */ {"LabelTable", "L"},
    /* 0D */ {"GotoLabel", "e"},
    /* 0E */ {"EatReturnValue", "o"},
    /* 0F */ {"Let", "ee"},
    /* 10 */ {"DynArrayElement", "ee"},
    /* 11 */ {"New", "eeee", "eeeee"},
    /* 12 */ {"ClassContext", "C"},
    /* 13 */ {"MetaCast", "oe"},
    /* 14 */ {"LetBool", "ee"},
    /* 15 */ {"EndParmValue", ""},
    /* 16 */ {"EndFunctionParms", ""},
    /* 17 */ {"Self", ""},
    /* 18 */ {"Skip", "(e>"},
    /* 19 */ {"Context", "C"},
    /* 1A */ {"ArrayElement", "ee"},
    /* 1B */ {"VirtualFunction", "Va"},
    /* 1C */ {"FinalFunction", "Fa"},
    /* 1D */ {"IntConst", "4"},
    /* 1E */ {"FloatConst", "f"},
    /* 1F */ {"StringConst", "s"},
    /* 20 */ {"ObjectConst", "o"},
    /* 21 */ {"NameConst", "n"},
    /* 22 */ {"RotationConst", "444"},
    /* 23 */ {"VectorConst", "fff"},
    /* 24 */ {"ByteConst", "1"},
    /* 25 */ {"IntZero", ""},
    /* 26 */ {"IntOne", ""},
    /* 27 */ {"True", ""},
    /* 28 */ {"False", ""},
    /* 29 */ {"NativeParm", "o"},
    /* 2A */ {"NoObject", ""},
    /* 2B */ {"?2B"},
    /* 2C */ {"IntConstByte", "1"},
    /* 2D */ {"BoolVariable", "e"},
    /* 2E */ {"DynamicCast", "oe"},
    /* 2F */ {"Iterator", "ej"},
    /* 30 */ {"IteratorPop", ""},
    /* 31 */ {"IteratorNext", ""},
    /* 32 */ {"StructCmpEq", "oee"},
    /* 33 */ {"StructCmpNe", "oee"},
    /* 34 */ {"UnicodeStringConst", "u"},
    /* 35 */ {"StructMember", "oo11e"},
    /* 36 */ {"DynArrayLength", "e"},
    /* 37 */ {"GlobalFunction", "Va"},
    /* 38 */ {"PrimitiveCast", "1e"},
    /* 39 */ {"DynArrayInsert", "eeee", "eee"},
    /* 3A */ {"ReturnNothing", "o"},
    /* 3B */ {"EqualEqual_DelDel", "a"},
    /* 3C */ {"NotEqual_DelDel", "a"},
    /* 3D */ {"EqualEqual_DelFunc", "a"},
    /* 3E */ {"NotEqual_DelFunc", "a"},
    /* 3F */ {"EmptyDelegate", ""},
    /* 40 */ {"DynArrayRemove", "eeee", "eee"},
    /* 41 */ {"DebugInfo", "4441"},
    /* 42 */ {"DelegateFunction", "1ona"},
    /* 43 */ {"DelegateProperty", "no", "n"},
    /* 44 */ {"LetDelegate", "ee"},
    /* 45 */ {"Conditional", "?"},
    /* 46 */ {"DynArrayFind", "e(ee)", "e(e)"},
    /* 47 */ {"DynArrayFindStruct", "e(eee)", "e(ee)"},
    /* 48 */ {"LocalOutVariable", "o"},
    /* 49 */ {"DefaultParmValue", "(e1)"},
    /* 4A */ {"EmptyParmValue", ""},
    /* 4B */ {"InstanceDelegate", "n"},
    /* 4C */ {"?4C"},
    /* 4D */ {"?4D"},
    /* 4E */ {"?4E"},
    /* 4F */ {"?4F"},
    /* 50 */ {"?50"},
    /* 51 */ {"InterfaceContext", "e"},
    /* 52 */ {"InterfaceCast", "oe"},
    /* 53 */ {"EndOfScript", ""},
    /* 54 */ {"DynArrayAdd", "eee", "ee"},
    /* 55 */ {"DynArrayAddItem", "e(ee)", "e(e)"},
    /* 56 */ {"DynArrayRemoveItem", "e(ee)", "e(e)"},
    /* 57 */ {"DynArrayInsertItem", "e(eee)", "e(ee)"},
    /* 58 */ {"DynArrayIterator", "ee1ej"},
    /* 59 */ {"DynArraySort", "e(ee)", "e(e)"},
    /* 5A */ {"JumpIfFilterEditorOnly", "j"},
    /* 5B */ {"?5B"},
    /* 5C */ {"?5C"},
    /* 5D */ {"?5D"},
    /* 5E */ {"?5E"},
    /* 5F */ {"?5F"},
};
static_assert(sizeof kOpcodes / sizeof kOpcodes[0] == EX_ExtendedNative,
              "one row per opcode below the native calls");

}  // namespace

const char* tok_name(uint8_t t) {
    if (t < EX_ExtendedNative) return kOpcodes[t].name;
    return t < EX_FirstNative ? "ExtendedNative" : "Native";
}

namespace {

// Reads one expression according to kOpcodes. The transcoder and the memory
// walker share it. S provides:
//   u8/u16/u32/i32/f32/ptr/name  read one operand (and emit it when transcoding)
//   pos()                        current memory-layout offset
//   me()                         true for the PC layout
//   ok()/fail(msg)
//   token, native, func_ref, virtual_call, context, branch  events
template <class S>
class Grammar {
public:
    explicit Grammar(S& stream) : s(stream) {}

    // Returns the token read, or -1 once the stream has failed.
    int expression(int depth = 0) {
        if (!s.ok()) return -1;
        if (depth > kMaxDepth) {
            s.fail("expression nesting too deep");
            return -1;
        }
        const int32_t at = s.pos();
        const uint8_t token = s.u8();
        if (!s.ok()) return -1;
        s.token(at, token);
        if (token >= EX_ExtendedNative) {
            // Low indices fit the token; higher ones continue in a second byte.
            const bool extended = token < EX_FirstNative;
            s.native(at, extended ? (token - EX_ExtendedNative) << 8 | s.u8() : token);
            arguments(depth + 1);
            return token;
        }
        const Opcode& op = kOpcodes[token];
        if (!op.operands) {
            char text[64];
            std::snprintf(text, sizeof text, "unknown token 0x%02X at %d", token, at);
            s.fail(text);
            return -1;
        }
        operands(op.pc_operands && s.me() ? op.pc_operands : op.operands, at, depth + 1);
        return s.ok() ? token : -1;
    }

private:
    static constexpr int kMaxDepth = 512;
    static constexpr int kMaxArguments = 256;
    static constexpr int kMaxLabels = 4096;
    static constexpr int kMaxString = 65536;

    // A forward skip: the stored distance and the offset it counts from.
    struct Span {
        uint16_t distance = 0;
        int32_t from = 0;
        int32_t target() const { return from + distance; }
    };

    S& s;

    Span span() {
        Span r;
        r.distance = s.u16();
        r.from = s.pos();
        return r;
    }

    void operands(const char* list, int32_t at, int depth) {
        Span skip;
        for (; *list; ++list) {
            const int32_t here = s.pos();
            switch (*list) {
            case '1': s.u8(); break;
            case '2': s.u16(); break;
            case '4': s.i32(); break;
            case 'f': s.f32(); break;
            case 'n': s.name(); break;
            case 'o': s.ptr(); break;
            case 'e': expression(depth); break;
            case 'a': arguments(depth); break;
            case 'j': s.branch(at, s.u16()); break;
            case '(': skip = span(); break;
            case ')': s.branch(at, skip.target(), here); break;
            case '>': s.branch(at, skip.target(), here + 1); break;
            case 'F': s.func_ref(here, s.ptr()); break;
            case 'V': s.virtual_call(here, s.name()); break;
            case 's': string([this] { return s.u8() != 0; }); break;
            case 'u': string([this] { return s.u16() != 0; }); break;
            case 'C': context(at, depth); break;
            case '?': conditional(at, depth); break;
            case 'K': switch_case(at, depth); break;
            case 'L': labels(at); break;
            }
        }
    }

    void arguments(int depth) {
        for (int count = 0;; ++count) {
            const int token = expression(depth);
            if (token < 0 || token == EX_EndFunctionParms) return;
            if (count == kMaxArguments) return s.fail("unterminated parameter list");
        }
    }

    template <class Next>
    void string(Next next) {
        for (int length = 0; s.ok() && next(); ++length)
            if (length == kMaxString) return s.fail("unterminated string");
    }

    // Object expression, then a member expression that is skipped on None.
    void context(int32_t at, int depth) {
        expression(depth);
        const uint16_t distance = s.u16();
        // PC stores the size of the result, console an object and a byte.
        if (s.me()) {
            s.u16();
        } else {
            s.ptr();
            s.u8();
        }
        const int32_t from = s.pos();
        const int member = expression(depth);
        s.context(at, distance, from, s.pos(), uint8_t(member));
    }

    // Condition, then two results, each behind its own skip distance.
    void conditional(int32_t at, int depth) {
        expression(depth);
        const Span on_true = span();
        expression(depth);
        const Span on_false = span();
        expression(depth);
        // The first skip does not count the second distance word.
        s.branch(at, on_true.target() + int32_t(sizeof on_false.distance), on_false.from);
        s.branch(at, on_false.target(), s.pos());
    }

    void switch_case(int32_t at, int depth) {
        const uint16_t next = s.u16();
        if (next == kNoSkip) return;  // the default label has no value
        s.branch(at, next);
        expression(depth);
    }

    void labels(int32_t at) {
        for (int count = 0;; ++count) {
            const Name label = s.name();
            const uint32_t target = s.u32();
            if (!s.ok() || label.none()) return;
            s.branch(at, target);
            if (count == kMaxLabels) return s.fail("unterminated label table");
        }
    }
};

struct Transcoder {
    const Package& pkg;
    const Linker& lk;
    Reader& r;
    std::vector<uint8_t>& out;
    std::string err;
    bool good = true;

    bool ok() const { return good && r.ok(); }
    bool me() const { return pkg.summary().is_me(); }
    void fail(const char* m) {
        if (good) err = m;
        good = false;
    }
    int32_t pos() const { return int32_t(out.size()); }
    void put(const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        out.insert(out.end(), b, b + n);
    }
    uint8_t u8() { uint8_t v = r.u8(); out.push_back(v); return v; }
    uint16_t u16() { uint16_t v = r.u16(); put(&v, 2); return v; }
    uint32_t u32() { uint32_t v = r.u32(); put(&v, 4); return v; }
    int32_t i32() { int32_t v = r.i32(); put(&v, 4); return v; }
    float f32() { float v = r.f32(); put(&v, 4); return v; }
    uint32_t ptr() {
        int32_t idx = r.i32();
        if (me() && (idx > pkg.summary().export_count || idx < -pkg.summary().import_count)) {
            fail("script reference outside package tables");
            return 0;
        }
        Object* o = lk.resolve(&pkg, idx);
        if (me() && idx && !o) {
            fail("unresolved script object");
            return 0;
        }
        uint32_t id = o ? o->id : 0;
        put(&id, 4);
        if (!pkg.summary().is_me()) {
            static const uint8_t zero[Linker::kScriptPtrSize - 4] = {};
            put(zero, sizeof zero);
        }
        return id;
    }
    Name name() {
        Name n = pkg.read_name(r);
        put(&n.index, 4);
        put(&n.number, 4);
        return n;
    }
    void token(int32_t, uint8_t) {}
    void native(int32_t, int) {}
    void func_ref(int32_t, uint32_t) {}
    void virtual_call(int32_t, Name) {}
    void context(int32_t, uint16_t, int32_t, int32_t, uint8_t) {}
    void branch(int32_t, int64_t, int32_t = -1) {}
};

struct MemWalker {
    const uint8_t* code;
    size_t size;
    const ScriptVisitor& v;
    int ptr_size;
    bool me() const { return ptr_size == 4; }
    size_t p = 0;
    std::string err;
    bool good = true;

    bool ok() const { return good; }
    void fail(const char* m) {
        if (good) err = m;
        good = false;
    }
    int32_t pos() const { return int32_t(p); }
    bool need(size_t n) {
        if (!good || p + n > size) { fail("read past end of bytecode"); return false; }
        return true;
    }
    uint8_t u8() { return need(1) ? code[p++] : 0; }
    uint16_t u16() { if (!need(2)) return 0; uint16_t x = mem_u16(&code[p]); p += 2; return x; }
    uint32_t u32() { if (!need(4)) return 0; uint32_t x = mem_u32(&code[p]); p += 4; return x; }
    int32_t i32() { return int32_t(u32()); }
    float f32() { if (!need(4)) return 0; float x = mem_f32(&code[p]); p += 4; return x; }
    uint32_t ptr() {
        if (!need(ptr_size)) return 0;
        uint32_t id = mem_u32(&code[p]);
        if (v.on_object_ref) v.on_object_ref(pos(), id);
        p += ptr_size;
        return id;
    }
    Name name() {
        if (!need(8)) return Name{};
        Name n = mem_name(&code[p]);
        if (v.on_name_ref) v.on_name_ref(pos(), n);
        p += 8;
        return n;
    }
    void token(int32_t at, uint8_t t) { if (v.on_token) v.on_token(at, t); }
    void native(int32_t at, int i) { if (v.on_native) v.on_native(at, i); }
    void func_ref(int32_t at, uint32_t id) { if (v.on_function_ref) v.on_function_ref(at, id); }
    void virtual_call(int32_t at, Name n) { if (v.on_virtual_call) v.on_virtual_call(at, n); }
    void branch(int32_t at, int64_t target, int32_t expected = -1) {
        if (v.on_branch) v.on_branch(at, target, expected);
    }
    void context(int32_t at, uint16_t k, int32_t a, int32_t b, uint8_t t) {
        if (v.on_context) v.on_context(at, k, a, b, t);
    }
};

}  // namespace

bool transcode_script(const Package& pkg, const Linker& lk, Reader& r, int32_t disk_size,
                      std::vector<uint8_t>& out, std::string* err) {
    out.clear();
    if (disk_size < 0 || size_t(disk_size) > r.remaining() || r.pos() + size_t(disk_size) > r.loaded()) {
        if (err) *err = "bytecode exceeds export";
        return false;
    }
    Reader script(r.here(), size_t(disk_size), pkg.summary().big_endian());
    Transcoder t{pkg, lk, script, out, {}, true};
    Grammar<Transcoder> grammar(t);
    while (t.ok() && script.remaining()) grammar.expression();
    if (!t.ok()) {
        if (err) *err = (t.err.empty() ? "read past end of script" : t.err) +
                        " (offset " + std::to_string(script.pos()) + ")";
        out.clear();
        return false;
    }
    r.skip(size_t(disk_size));
    return true;
}

static bool walk_code(const std::vector<uint8_t>& code, int ptr_size,
                      const ScriptVisitor& v, std::string* err) {
    MemWalker w{code.data(), code.size(), v, ptr_size, 0, {}, true};
    Grammar<MemWalker> grammar(w);
    while (w.ok() && w.p < code.size()) grammar.expression();
    if (!w.ok() && err) *err = w.err;
    return w.ok();
}

bool walk_script(const std::vector<uint8_t>& code, const ScriptVisitor& v, std::string* err) {
    return walk_code(code, Linker::kScriptPtrSize, v, err);
}

bool walk_script(const Struct& node, const ScriptVisitor& v, std::string* err) {
    return walk_code(node.script, script_ptr_size(&node), v, err);
}

int32_t script_expr_end(const uint8_t* code, int32_t size, int32_t at, const Struct* node) {
    static const ScriptVisitor none;
    MemWalker w{code, size_t(size), none, script_ptr_size(node), size_t(at), {}, true};
    Grammar<MemWalker>(w).expression();
    return w.ok() ? int32_t(w.p) : -1;
}

std::string disassemble(const Linker& lk, const Struct* s) {
    std::string out;
    ScriptVisitor v;
    char buf[256];
    v.on_token = [&](int32_t at, uint8_t t) {
        std::snprintf(buf, sizeof buf, "%5d  %02X %s\n", at, t, tok_name(t));
        out += buf;
        if ((t <= EX_StateVariable || t == EX_LocalOutVariable || t == EX_StructMember) &&
            size_t(at + 5) <= s->script.size()) {
            uint32_t id = 0;
            std::memcpy(&id, s->script.data() + at + 1, 4);
            Object* o = lk.object(id);
            out += "         property " + (o ? o->path() : std::string("None")) + "\n";
        }
        // What a branch or a number needs to be read: the target of the jump, the value of the constant.
        const auto value = [&](auto into, const char* form) {
            if (size_t(at) + 1 + sizeof into > s->script.size()) return;
            std::memcpy(&into, s->script.data() + at + 1, sizeof into);
            std::snprintf(buf, sizeof buf, form, into);
            out += buf;
        };
        if (t == EX_Jump || t == EX_JumpIfNot) value(uint16_t{}, "         to %u\n");
        if (t == EX_IntConst) value(int32_t{}, "         = %d\n");
        if (t == EX_IntConstByte || t == EX_ByteConst) value(uint8_t{}, "         = %u\n");
        if (t == EX_FloatConst) value(float{}, "         = %g\n");
    };
    v.on_native = [&](int32_t, int idx) {
        auto it = lk.natives_by_index().find(idx);
        std::snprintf(buf, sizeof buf, "         native %d %s\n", idx,
                      it != lk.natives_by_index().end() ? it->second->path().c_str() : "?");
        out += buf;
    };
    v.on_function_ref = [&](int32_t, uint32_t id) {
        Object* o = lk.object(id);
        out += "         -> " + (o ? o->path() : std::string("None")) + "\n";
    };
    v.on_virtual_call = [&](int32_t, Name n) { out += "         -> ." + names().str(n) + "\n"; };
    std::string err;
    if (!walk_script(*s, v, &err)) out += "  !! " + err + "\n";
    return out;
}

}  // namespace amr
