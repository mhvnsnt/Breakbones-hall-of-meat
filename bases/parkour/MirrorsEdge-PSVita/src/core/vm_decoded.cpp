// Runs the decoded copy of a script (vm_decoded.h) and makes it.
//
// Every operation here does what the tokens it stands for do in vm.cpp, in the
// same order: the same reads, writes, last lvalue, step count and messages.
#include "vm_decoded.h"
#include "host_checks.h"

#include <cmath>
#include <cstdlib>
#include <new>

#include "perf.h"
#include "script_profile.h"
#include "vm_inline.h"
#include "world.h"

namespace amr {

using namespace vm_detail;

bool vm_original_code = std::getenv("ME_VM_ORIGINAL") != nullptr;
bool calls_slow = std::getenv("ME_CALLS_SLOW") != nullptr;
bool context_slow = std::getenv("ME_CONTEXT_SLOW") != nullptr;

namespace {

// Runs of a script before it is decoded. One-time code is left alone, and the
// functions of a new level are not all decoded in one frame.
constexpr uint8_t kRunsBeforeDecoding = 16;

template <class T>
inline T load(const uint8_t* at) {
    T v;
    std::memcpy(&v, at, sizeof v);
    return v;
}
template <class T>
inline void store(uint8_t* at, T v) { std::memcpy(at, &v, sizeof v); }
inline float as_float(uint32_t bits) { float v; std::memcpy(&v, &bits, 4); return v; }
inline uint32_t bits_of(float v) { uint32_t bits; std::memcpy(&bits, &v, 4); return bits; }

constexpr bool kPointerIs4 = sizeof(void*) == 4;

}  // namespace

void Vm::no_storage(Frame& f) { fail(&f, "instance variable on an object without storage"); }

template <int W>
inline uint8_t* Vm::local_address(Frame& f, const uint8_t* operand) {
    auto* p = Operand<W>::template load<Property>(operand);
    uint8_t* address = f.locals + p->offset;
    prop = p;
    prop_addr = address;
    prop_object = nullptr;
    return address;
}

// Bytes is the size of the property, 0 when only the property knows it.
template <int W, int Bytes>
inline uint8_t* Vm::instance_address(Frame& f, Object* ctx, const uint8_t* operand) {
    auto* p = Operand<W>::template load<Property>(operand);
    if (!ctx) no_storage(f);
    prop = p;
    uint8_t* address = ctx->props;
    if (!address) no_storage(f);
    int32_t limit = ctx->props_size;
    if (!limit) limit = ctx->cls ? ctx->cls->props_size : 0;
    const int32_t offset = p->offset;
    address = offset <= limit - (Bytes ? Bytes : p->size()) ? address + offset : nullptr;
    prop_addr = address;
    prop_object = address ? ctx : nullptr;
    return address;
}

template <int W>
Object* Vm::object_value(Frame& f, Object* ctx) {
next:
    const uint8_t* at = f.code + f.ip;
    constexpr Op local = kPointerIs4 ? Op::Local4 : Op::Local8;
    constexpr Op instance = kPointerIs4 ? Op::Instance4 : Op::Instance8;
    if (*at == instance) {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = instance_address<W, sizeof(void*)>(f, ctx, at + 1);
        return address ? load<Object*>(address) : nullptr;
    }
    if (*at == local) {
        ++steps_;
        f.ip += 1 + W;
        return load<Object*>(local_address<W>(f, at + 1));
    }
    if (*at == EX_NoObject) {
        ++steps_;
        ++f.ip;
        return nullptr;
    }
    Object* object = nullptr;
    auto* const result = reinterpret_cast<uint8_t*>(&object);
    if (*at == Op::ContextOf) {
        ++steps_;
        const int32_t receiver_ip = ++f.ip;
        prop = nullptr;
        ctx = object_value<W>(f, ctx);
        if (ctx) {
            f.ip += W == 4 ? 4 : 2 + W + 1;
            goto next;
        }
        none_context(f, result, receiver_ip);
        return object;
    }
    if (*at == Op::CallName) call_named<W>(f, ctx, at, result);
    else run<W>(f, ctx, result);
    return object;
}

template <int W>
uint8_t Vm::byte_value(Frame& f, Object* ctx) {
next:
    const uint8_t* at = f.code + f.ip;
    if (*at == EX_ByteConst) {
        ++steps_;
        f.ip += 2;
        return at[1];
    }
    if (*at == Op::Instance1) {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = instance_address<W, 1>(f, ctx, at + 1);
        return address ? *address : 0;
    }
    if (*at == Op::Local1) {
        ++steps_;
        f.ip += 1 + W;
        return *local_address<W>(f, at + 1);
    }
    if (*at == Op::ContextOf) {
        ++steps_;
        const int32_t receiver_ip = ++f.ip;
        prop = nullptr;
        ctx = object_value<W>(f, ctx);
        if (ctx) {
            f.ip += W == 4 ? 4 : 2 + W + 1;
            goto next;
        }
        uint8_t none = 0;
        none_context(f, &none, receiver_ip);
        return none;
    }
    uint8_t v = 0;
    run<W>(f, ctx, &v);
    return v;
}

// [A][EX_Skip W][B][EX_EndFunctionParms]. W covers B and the end token.
template <int W>
inline bool Vm::logical(Frame& f, bool conjunction) {
    ++steps_;
    ++natives_;
    ++f.ip;
    skipped_optional_ = false;
    const bool a = value<W>(f, f.object) != 0;
    if (f.code[f.ip] != EX_Skip) fail(&f, conjunction ? "&& without EX_Skip" : "|| without EX_Skip");
    const uint16_t skip = mem_u16(f.code + f.ip + 1);
    f.ip += 3;
    if (a != conjunction) {
        f.ip += skip;
        return a;
    }
    skipped_optional_ = false;
    const bool b = value<W>(f, f.object) != 0;
    ++f.ip;
    return b;
}

// The four bytes of an expression that is an int, a float or a bool. Same as
// run() into a zeroed word.
template <int W>
uint32_t Vm::value(Frame& f, Object* ctx) {
next:
    const uint8_t* const at = f.code + f.ip;
    uint32_t a, b;
    // Arguments are evaluated on the object that runs the code, not on `ctx`.
    // Only the last argument leaves its mark on skipped_optional_.
    const auto two = [&]() __attribute__((always_inline)) {
        ++steps_;
        ++natives_;
        ++f.ip;
        a = value<W>(f, f.object);
        skipped_optional_ = false;
        b = value<W>(f, f.object);
        end_arguments(f);
    };
    const auto one = [&]() __attribute__((always_inline)) {
        ++steps_;
        ++natives_;
        ++f.ip;
        skipped_optional_ = false;
        a = value<W>(f, f.object);
        end_arguments(f);
    };
    const auto objects = [&] {
        ++steps_;
        ++natives_;
        ++f.ip;
        const Object* x = object_value<W>(f, f.object);
        skipped_optional_ = false;
        const Object* y = object_value<W>(f, f.object);
        end_arguments(f);
        return x == y;
    };
    // `a op= b`: the variable keeps its address while b is evaluated.
    float discarded;
    const auto compound = [&]() -> float* {
        ++steps_;
        ++natives_;
        ++f.ip;
        discarded = 0;
        prop_addr = nullptr;
        prop = nullptr;
        prop_object = nullptr;
        run<W>(f, f.object, reinterpret_cast<uint8_t*>(&discarded));
        auto* target = prop_addr ? reinterpret_cast<float*>(prop_addr) : &discarded;
        if (prop_addr) wrote(prop_object, prop);
        skipped_optional_ = false;
        b = value<W>(f, f.object);
        end_arguments(f);
        return target;
    };
    switch (*at) {
    case Op::Local4:
        ++steps_;
        f.ip += 1 + W;
        return load<uint32_t>(local_address<W>(f, at + 1));
    case Op::Instance4: {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = instance_address<W, 4>(f, ctx, at + 1);
        return address ? load<uint32_t>(address) : 0;
    }
    case Op::BoolLocal: {
        steps_ += 2;
        f.ip += 2 + W;
        const uint8_t* address = local_address<W>(f, at + 2);
        return bool_get(prop, address);
    }
    case Op::BoolInstance: {
        steps_ += 2;
        f.ip += 2 + W;
        prop_addr = nullptr;
        const uint8_t* address = instance_address<W, 4>(f, ctx, at + 2);
        return address && bool_get(prop, address);
    }
    case Op::MemberOfLocal4: {
        steps_ += 2;
        f.ip += 4 + 3 * W;
        uint8_t* address = local_address<W>(f, at + 4 + 2 * W);
        prop = Operand<W>::template load<Property>(at + 1);
        prop_addr = address += prop->offset;
        return load<uint32_t>(address);
    }
    case Op::MemberOfInstance4: {
        steps_ += 2;
        f.ip += 4 + 3 * W;
        uint8_t* address = instance_address<W, 0>(f, ctx, at + 4 + 2 * W);
        prop = Operand<W>::template load<Property>(at + 1);
        if (!address) return 0;
        prop_addr = address += prop->offset;
        return load<uint32_t>(address);
    }
    case Op::Member4: {
        ++steps_;
        f.ip += 3 + 2 * W;
        prop_addr = nullptr;
        {
            MemberBase base(*this, f.code[f.ip]);
            run<W>(f, ctx, nullptr);
        }
        prop = Operand<W>::template load<Property>(at + 1);
        if (!prop_addr) return 0;
        prop_addr += prop->offset;
        return load<uint32_t>(prop_addr);
    }
    case Op::Not: one(); return !a;
    case Op::And: return logical<W>(f, true);
    case Op::Or: return logical<W>(f, false);
    case Op::MultiplyFloat: two(); return bits_of(as_float(a) * as_float(b));
    case Op::DivideFloat: 
        two();
        if (as_float(b) == 0.f) warn(f, "Divide by zero");
        return bits_of(as_float(a) / as_float(b));
    case Op::AddFloat: two(); return bits_of(as_float(a) + as_float(b));
    case Op::SubtractFloat: two(); return bits_of(as_float(a) - as_float(b));
    case Op::NegateFloat: one(); return bits_of(-as_float(a));
    case Op::AbsFloat: one(); return bits_of(std::fabs(as_float(a)));
    case Op::LessFloat: two(); return as_float(a) < as_float(b);
    case Op::GreaterFloat: two(); return as_float(a) > as_float(b);
    case Op::LessEqualFloat: two(); return as_float(a) <= as_float(b);
    case Op::GreaterEqualFloat: two(); return as_float(a) >= as_float(b);
    case Op::EqualFloat: two(); return as_float(a) == as_float(b);
    case Op::NotEqualFloat: two(); return as_float(a) != as_float(b);
    case Op::AddInt: two(); return a + b;
    case Op::SubtractInt: two(); return a - b;
    case Op::LessInt: two(); return int32_t(a) < int32_t(b);
    case Op::GreaterInt: two(); return int32_t(a) > int32_t(b);
    case Op::LessEqualInt: two(); return int32_t(a) <= int32_t(b);
    case Op::GreaterEqualInt: two(); return int32_t(a) >= int32_t(b);
    case Op::EqualInt: two(); return a == b;
    case Op::NotEqualInt: two(); return a != b;
    case Op::EqualObject: return objects();
    case Op::NotEqualObject: return !objects();
    case Op::EqualBool: two(); return (a != 0) == (b != 0);
    case Op::NotEqualBool: two(); return (a != 0) != (b != 0);
    case Op::MultiplyEqualFloat: { float* target = compound(); return bits_of(*target *= as_float(b)); }
    case Op::AddEqualFloat: { float* target = compound(); return bits_of(*target += as_float(b)); }
    case Op::SubtractEqualFloat: { float* target = compound(); return bits_of(*target -= as_float(b)); }
    case EX_IntConst:
    case EX_FloatConst:
        ++steps_;
        f.ip += 5;
        return load<uint32_t>(at + 1);
    case EX_IntConstByte:
        ++steps_;
        f.ip += 2;
        return at[1];
    case EX_IntZero:
    case EX_False:
        ++steps_;
        ++f.ip;
        return 0;
    case EX_IntOne:
    case EX_True:
        ++steps_;
        ++f.ip;
        return 1;
    case EX_BoolVariable:
        ++steps_;
        ++f.ip;
        prop_addr = nullptr;
        run<W>(f, ctx, nullptr);
        return prop_addr && prop && bool_get(prop, prop_addr);
    case EX_PrimitiveCast:
        if (at[1] == 0x3A) {
            ++steps_;
            f.ip += 2;
            return byte_value<W>(f, ctx);
        }
        if (at[1] == 0x3F) {
            ++steps_;
            f.ip += 2;
            return bits_of(float(int32_t(value<W>(f, ctx))));
        }
        break;
    case Op::ContextOf: {
        ++steps_;
        const int32_t receiver_ip = ++f.ip;
        prop = nullptr;
        Object* receiver = object_value<W>(f, ctx);
        if (!receiver) {
            uint32_t v = 0;
            none_context(f, reinterpret_cast<uint8_t*>(&v), receiver_ip);
            return v;
        }
        f.ip += W == 4 ? 4 : 2 + W + 1;
        ctx = receiver;
        goto next;
    }
    case Op::CallName: {
        uint32_t v = 0;
        call_named<W>(f, ctx, at, reinterpret_cast<uint8_t*>(&v));
        return v;
    }
    case Op::CallNative:
    case Op::CallAddress: {
        uint32_t v = 0;
        call_address<W>(f, ctx, at, reinterpret_cast<uint8_t*>(&v));
        return v;
    }
    default: break;
    }
    uint32_t v = 0;
    run<W>(f, ctx, reinterpret_cast<uint8_t*>(&v));
    return v;
}

template <int W>
void Vm::run(Frame& f, Object* ctx, uint8_t* result) {
next:
    const uint8_t* const at = f.code + f.ip;
    switch (*at) {
    case Op::Original: {
        const uint8_t t = f.raw[f.ip++];
        ++steps_;
        if (t >= EX_ExtendedNative) return step_native(f, ctx, result);
        return step_token(f, ctx, t, result);
    }
    case Op::Local4: {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = local_address<W>(f, at + 1);
        if (result) store(result, load<uint32_t>(address));
        return;
    }
    case Op::Local8: {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = local_address<W>(f, at + 1);
        if (result) store(result, load<uint64_t>(address));
        return;
    }
    case Op::Local1: {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = local_address<W>(f, at + 1);
        if (result) *result = *address;
        return;
    }
    case Op::Local12:
    case Op::LocalAny: {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = local_address<W>(f, at + 1);
        if (result) copy_var(prop, result, address);
        return;
    }
    case Op::Instance4: {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = instance_address<W, 4>(f, ctx, at + 1);
        if (result) store(result, address ? load<uint32_t>(address) : 0u);
        return;
    }
    case Op::Instance8: {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = instance_address<W, 8>(f, ctx, at + 1);
        if (result) store(result, address ? load<uint64_t>(address) : uint64_t(0));
        return;
    }
    case Op::Instance1: {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = instance_address<W, 1>(f, ctx, at + 1);
        if (result) *result = address ? *address : 0;
        return;
    }
    case Op::Instance12:
    case Op::InstanceAny: {
        ++steps_;
        f.ip += 1 + W;
        const uint8_t* address = instance_address<W, 0>(f, ctx, at + 1);
        if (!result) return;
        if (address) copy_var(prop, result, address);
        else zero_result(prop, 0, result);
        return;
    }
    case Op::OutVariable: {
        ++steps_;
        f.ip += 1 + W;
        auto* p = Operand<W>::template load<Property>(at + 1);
        const OutParm* o = f.out_parms;
        while (o && o->prop != p) o = o->next;
        prop = p;
        prop_addr = o ? o->addr : f.locals + p->offset;
        prop_object = nullptr;
        if (result) copy_var(p, result, prop_addr);
        return;
    }
    case Op::MemberAny: {
        ++steps_;
        f.ip += 3 + 2 * W;
        prop_addr = nullptr;
        {
            MemberBase base(*this, f.code[f.ip]);
            run<W>(f, ctx, nullptr);
        }
        auto* member = Operand<W>::template load<Property>(at + 1);
        prop = member;
        if (prop_addr) prop_addr += member->offset;
        if (!result) return;
        if (prop_addr) prop_copy(member, result, prop_addr);
        else zero_result(member, 0, result);
        return;
    }
    case Op::LetLocal4: {
        steps_ += 2;
        f.ip += 2 + W;
        length_target_ = nullptr;
        uint8_t* address = local_address<W>(f, at + 2);
        store(address, value<W>(f, ctx));
        return;
    }
    case Op::LetLocal: {
        steps_ += 2;
        f.ip += 2 + W;
        length_target_ = nullptr;
        run<W>(f, ctx, local_address<W>(f, at + 2));
        return;
    }
    case Op::LetInstance4: {
        steps_ += 2;
        f.ip += 2 + W;
        prop_addr = nullptr;
        prop = nullptr;
        length_target_ = nullptr;
        uint8_t* address = instance_address<W, 4>(f, ctx, at + 2);
        if (!address) return missing_assignment(f, ctx);
        store(address, value<W>(f, ctx));  // no watched field, see decode_as
        return;
    }
    case Op::LetBoolLocal: {
        steps_ += 3;
        f.ip += 3 + W;
        uint8_t* address = local_address<W>(f, at + 3);
        Property* p = prop;
        bool_set(p, address, value<W>(f, ctx) != 0);
        return;
    }
    case Op::LetBoolInstance: {
        steps_ += 3;
        f.ip += 3 + W;
        prop_addr = nullptr;
        prop = nullptr;
        uint8_t* address = instance_address<W, 4>(f, ctx, at + 3);
        Property* p = prop;
        const bool v = value<W>(f, ctx) != 0;
        if (!address) return warn(f, "bool assignment through None");
        bool_set(p, address, v);  // no watched field, see decode_as
        return;
    }
    case Op::ObjectAddress:
        ++steps_;
        f.ip += 1 + W;
        if (result) put_object(result, Operand<W>::template load<Object>(at + 1));
        return;
    case Op::CallNative:
    case Op::CallAddress: return call_address<W>(f, ctx, at, result);
    case Op::CallName: return call_named<W>(f, ctx, at, result);
    case Op::CastAddress: {
        ++steps_;
        f.ip += 1 + W;
        Object* object = object_value<W>(f, ctx);
        if (object && !dynamic_cast_matches(object, Operand<W>::template load<Class>(at + 1))) object = nullptr;
        if (result) put_object(result, object);
        return;
    }
    case Op::BoolLocal:
    case Op::BoolInstance:
        if (!result) {
            // The variable of an assignment: only its address counts.
            ++steps_;
            ++f.ip;
            prop_addr = nullptr;
            goto next;
        }
        store(result, value<W>(f, ctx));
        return;
    case Op::Member4:
    case Op::MemberOfLocal4:
    case Op::MemberOfInstance4: {
        const uint32_t v = value<W>(f, ctx);
        if (result) store(result, v);
        return;
    }
    case Op::Not: case Op::And: case Op::Or:
    case Op::MultiplyFloat: case Op::DivideFloat: case Op::AddFloat: case Op::SubtractFloat:
    case Op::NegateFloat: case Op::AbsFloat:
    case Op::LessFloat: case Op::GreaterFloat: case Op::LessEqualFloat: case Op::GreaterEqualFloat:
    case Op::EqualFloat: case Op::NotEqualFloat:
    case Op::AddInt: case Op::SubtractInt:
    case Op::LessInt: case Op::GreaterInt: case Op::LessEqualInt: case Op::GreaterEqualInt:
    case Op::EqualInt: case Op::NotEqualInt:
    case Op::EqualObject: case Op::NotEqualObject: case Op::EqualBool: case Op::NotEqualBool:
    case Op::MultiplyEqualFloat: case Op::AddEqualFloat: case Op::SubtractEqualFloat: {
        const uint32_t v = value<W>(f, ctx);
        if (result) store(result, v);
        return;
    }
    case Op::ContextOf:
    case EX_Context: {
        ++steps_;
        const int32_t receiver_ip = ++f.ip;
        prop = nullptr;
        Object* receiver = object_value<W>(f, ctx);
        if (!receiver) return none_context(f, result, receiver_ip);
        f.ip += W == 4 ? 4 : 2 + W + 1;
        ctx = receiver;
        goto next;
    }
    case EX_VirtualFunction:
    case EX_GlobalFunction: {
        ++steps_;
        f.ip += 9;
        const Name name = mem_name(at + 1);
        Function* fn = virtual_function(f, ctx, name, *at == EX_GlobalFunction);
        if (!fn) missing_virtual(f, ctx, name);
        return call_any<W>(f, ctx, fn, result);
    }
    case EX_Let: {
        ++steps_;
        ++f.ip;
        prop_addr = nullptr;
        prop = nullptr;
        length_target_ = nullptr;
        run<W>(f, ctx, nullptr);
        if (length_target_) return assign_length(f, ctx);
        uint8_t* target = prop_addr;
        Property* p = prop;
        Object* owner = prop_object;
        if (!target) return missing_assignment(f, ctx);
        run<W>(f, ctx, target);
        if (owner) note_store(owner, p, target);
        wrote(owner, p);
        if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component)) note_collision_write(p);
        return;
    }
    case EX_LetBool: {
        ++steps_;
        ++f.ip;
        prop_addr = nullptr;
        prop = nullptr;
        prop_object = nullptr;
        run<W>(f, ctx, nullptr);
        uint8_t* target = prop_addr;
        Property* p = prop;
        Object* owner = prop_object;
        const bool v = value<W>(f, ctx) != 0;
        if (target && p && p->pk == PropKind::Bool) {
            bool_set(p, target, v);
            wrote(owner, p);
            note_collision_write(p);
        } else if (!target) warn(f, "bool assignment through None");
        return;
    }
    case EX_BoolVariable:
        ++steps_;
        ++f.ip;
        prop_addr = nullptr;
        run<W>(f, ctx, nullptr);
        if (result) put_bool(result, prop_addr && prop && bool_get(prop, prop_addr));
        return;
    case EX_Jump:
        ++steps_;
        f.ip = mem_u16(at + 1);
        return;
    case EX_JumpIfNot:
        ++steps_;
        f.ip += 3;
        if (!value<W>(f, ctx)) f.ip = mem_u16(at + 1);
        return;
    case EX_Nothing:
    case EX_EndParmValue:
        ++steps_;
        ++f.ip;
        return;
    case EX_EndFunctionParms:
        // An omitted trailing argument. finish() consumes the token.
        ++steps_;
        skipped_optional_ = true;
        prop_object = nullptr;
        return;
    case EX_EmptyParmValue:
        ++steps_;
        ++f.ip;
        skipped_optional_ = true;
        return;
    case EX_DefaultParmValue:
        ++steps_;
        f.ip += 3;
        if (!skipped_optional_) {
            f.ip += mem_u16(at + 1);
        } else {
            while (f.code[f.ip] != EX_EndParmValue) run<W>(f, ctx, result);
            ++f.ip;
        }
        skipped_optional_ = false;
        return;
    case EX_Skip:
        ++steps_;
        f.ip += 3;
        goto next;
    case EX_Self:
        ++steps_;
        ++f.ip;
        if (result) put_object(result, ctx);
        return;
    case EX_NoObject:
        ++steps_;
        ++f.ip;
        if (result) put_object(result, nullptr);
        return;
    case EX_IntConst:
    case EX_FloatConst:
        ++steps_;
        f.ip += 5;
        if (result) store(result, load<uint32_t>(at + 1));
        return;
    case EX_NameConst:
        ++steps_;
        f.ip += 9;
        if (result) store(result, load<uint64_t>(at + 1));
        return;
    case EX_ByteConst:
        ++steps_;
        f.ip += 2;
        if (result) *result = at[1];
        return;
    case EX_IntConstByte:
        ++steps_;
        f.ip += 2;
        if (result) store(result, uint32_t(at[1]));
        return;
    case EX_IntZero:
    case EX_False:
        ++steps_;
        ++f.ip;
        if (result) store(result, 0u);
        return;
    case EX_IntOne:
    case EX_True:
        ++steps_;
        ++f.ip;
        if (result) store(result, 1u);
        return;
    case EX_DynArrayLength:
        ++steps_;
        ++f.ip;
        prop = nullptr;
        prop_addr = nullptr;
        run<W>(f, ctx, nullptr);
        if (!prop_addr || !prop || prop->pk != PropKind::Array) {
            prop = nullptr;
            prop_addr = nullptr;
            if (result) put_int(result, 0);
            return;
        }
        if (result) {
            put_int(result, reinterpret_cast<ScriptArray*>(prop_addr)->num);
        } else {
            length_target_ = reinterpret_cast<ScriptArray*>(prop_addr);
            length_inner_ = static_cast<Property*>(prop->ref);
        }
        return;
    case EX_DynArrayElement: {
        ++steps_;
        ++f.ip;
        const auto index = int32_t(value<W>(f, ctx));
        prop = nullptr;
        prop_addr = nullptr;
        run<W>(f, ctx, nullptr);
        return array_element(f, index, result);
    }
    case EX_Conditional: {
        ++steps_;
        ++f.ip;
        const bool condition = value<W>(f, ctx) != 0;
        const uint16_t skip = mem_u16(f.code + f.ip);
        f.ip += 2;
        if (!condition) {
            f.ip += skip + 2;
            goto next;
        }
        run<W>(f, ctx, result);
        f.ip += 2 + mem_u16(f.code + f.ip);
        return;
    }
    case EX_PrimitiveCast:
        if (at[1] == 0x3A || at[1] == 0x3F) {
            const uint32_t v = value<W>(f, ctx);
            if (result) store(result, v);
            return;
        }
        ++steps_;
        f.ip += 2;
        return primitive_cast(f, ctx, at[1], result);
    default:
        // Natives, and tokens that keep their number for the code that looks
        // for them: EX_Return, EX_Case, EX_EndOfScript, those of iterators.
        ++steps_;
        ++f.ip;
        if (*at >= EX_ExtendedNative) return step_native(f, ctx, result);
        return step_token(f, ctx, *at, result);
    }
}

void Vm::run_any(Frame& f, Object* ctx, uint8_t* result) {
#ifndef ME_VITA
    if (f.operand_width != 4) return run<8>(f, ctx, result);
#endif
    run<4>(f, ctx, result);
}

template <int W>
void Vm::run_body(Frame& f, uint8_t* result) {
    while (f.ip < f.code_size) {
        const uint8_t* const at = f.code + f.ip;
        switch (*at) {
        case EX_JumpIfNot:
            ++steps_;
            f.ip += 3;
            if (!value<W>(f, f.object)) f.ip = mem_u16(at + 1);
            continue;
        case EX_Jump:
            ++steps_;
            f.ip = mem_u16(at + 1);
            continue;
        case EX_EndOfScript: return;
        case EX_EndFunctionParms: fail(&f, "stray EX_EndFunctionParms at statement level");
        case EX_Return: {
            ++f.ip;
            Property* p = static_cast<Function*>(f.node)->return_prop;
            // The void epilogue is a single no-op expression.
            if (at[1] == EX_Nothing && (result || !p)) {
                if (!result) std::memset(discard_, 0, 16);
                ++f.ip;
                ++steps_;
                return;
            }
            if (result) return run<W>(f, f.object, result);
            std::memset(discard_, 0, p ? size_t(p->size()) : 16);
            run<W>(f, f.object, discard_);
            if (p) prop_destroy(p, discard_);
            return;
        }
        default: run<W>(f, f.object, discard_);
        }
    }
}

// --- calls between decoded scripts ----------------------------------------------

// Same as call_native() while nobody measures.
inline void Vm::call_native_address(Frame& f, Object* ctx, Function* fn, uint8_t* result) {
    if (!(fn->func_flags & FUNC_Native) || fn->native_owner != this || !fn->native_fn || perf::on ||
        perf::exclusive_on)
        return call_function(f, ctx, fn, result);
    ++stats_.calls;
    ++natives_;
    if (!(fn->func_flags & FUNC_Still)) ++world_touches;
    fn->native_fn(*this, f, ctx, result);
    skipped_optional_ = false;
}

// A function given by its address in the code.
template <int W>
void Vm::call_address(Frame& f, Object* ctx, const uint8_t* at, uint8_t* result) {
    ++steps_;
    f.ip += 1 + W;
    auto* fn = Operand<W>::template load<Function>(at + 1);
    if (*at == Op::CallNative) return call_native_address(f, ctx, fn, result);
    call_any<W>(f, ctx, fn, result);
}

// A function given by its name. The site remembers the last one with the class and the state it
// was found for. Both are read again on every call: the arguments of the last call may have
// moved this object to another state.
template <int W>
void Vm::call_named(Frame& f, Object* ctx, const uint8_t* at, uint8_t* result) {
    ++steps_;
    f.ip += 9;
    if (!ctx || !ctx->cls) missing_virtual(f, ctx, Name{load<uint32_t>(at + 1), 0});
    const State* state = dispatch_state(ctx);
    auto& e = virtual_cache_[load<uint32_t>(at + 5)];
    if (e.site != at || e.target.cls != ctx->cls || e.target.state != state) {
        const Name name{load<uint32_t>(at + 1), 0};
        e = {at, {ctx->cls, state, name_key(name), resolve_function(ctx->cls, state, name)}};
        if (!e.target.fn) missing_virtual(f, ctx, name);
    }
    Function* fn = e.target.fn;
    if (!fn) missing_virtual(f, ctx, Name{load<uint32_t>(at + 1), 0});
    if (fn->func_flags & FUNC_Native) return call_native_address(f, ctx, fn, result);
    call_any<W>(f, ctx, fn, result);
}

template <int W>
void Vm::call_any(Frame& caller, Object* self, Function* fn, uint8_t* result) {
    DecodedScript* script = fn->decoded.script;
    if (script && script->serial == decoded_serial_ && script->width == W && !perf::on &&
        code_mode_ == VmCode::Decoded)
        return call_decoded<W>(caller, self, fn, *script, result);
    call_function(caller, self, fn, result);
}

// call_function() with the parameters of `fn` already sorted out.
template <int W>
void Vm::call_decoded(Frame& caller, Object* self, Function* fn, DecodedScript& script, uint8_t* result) {
    ++stats_.calls;
#if ME_HOST_CHECKS
    script_profile::Invocation profile_call(fn, self, caller.node);
#endif
    // Locals and the list of out parameters come from the script stack.
    struct Stack {
        size_t& top;
        size_t start;
        ~Stack() { top = start; }
    } stack{stack_top_, stack_top_};
    const size_t list = script.outs * sizeof(OutParm);
    if (stack_top_ + size_t(script.frame) + list > stack_.size()) fail(nullptr, "script stack overflow");
    uint8_t* const locals = stack_.data() + stack_top_;
    auto* const outs = reinterpret_cast<OutParm*>(locals + script.frame);
    stack_top_ += size_t(script.frame) + ((list + 15) & ~size_t(15));
    std::memset(locals, 0, size_t(script.frame));

    Frame f;
    f.node = fn;
    f.object = self;
    f.raw = fn->script.data();
    f.code = script.code();
    f.code_size = script.size;
    f.locals = locals;
    f.prev = &caller;
    f.operand_width = W;

    const DecodedParm* const parms = script.parm();
    int count = 0, out = 0;
    for (; caller.code[caller.ip] != EX_EndFunctionParms; ++count) {
        if (count >= script.parms) {
            surplus_argument(caller, self, fn, count);
            continue;
        }
        const DecodedParm& parm = parms[count];
        uint8_t* slot = locals + parm.offset;
        skipped_optional_ = false;
        if (parm.flags & DecodedParm::Four) {
            store(slot, value<W>(caller, caller.object));
        } else if (parm.flags & DecodedParm::Out) {
            prop_addr = nullptr;
            prop_object = nullptr;
            run<W>(caller, caller.object, slot);
            // The callee works on the caller's variable. An omitted argument has none.
            if (prop_addr) {
                if (parm.flags & DecodedParm::Owns) prop_destroy(parm.property, slot);
                std::memset(slot, 0, size_t(parm.property->size()));
                slot = prop_addr;
                lend(prop_object, parm.property);
                lent(prop_object, prop);
            }
            outs[out++] = OutParm{parm.property, slot, nullptr};
        } else {
            run<W>(caller, caller.object, slot);
        }
        if (!(parm.flags & DecodedParm::Optional)) continue;
        if (skipped_optional_ && (parm.flags & DecodedParm::Defaults)) {
            auto* type = static_cast<ScriptStruct*>(parm.property->ref);
            struct_copy(type, slot, type->defaults.data());
        }
        // Run or skip the EX_DefaultParmValue of this parameter.
        run<W>(f, self, slot);
    }
    ++caller.ip;
    for (; count < script.parms && (parms[count].flags & DecodedParm::Optional); ++count) {
        uint8_t* slot = locals + parms[count].offset;
        if (parms[count].flags & DecodedParm::Out) outs[out++] = OutParm{parms[count].property, slot, nullptr};
        skipped_optional_ = true;
        run<W>(f, self, slot);
    }
    for (int i = 1; i < out; ++i) outs[i - 1].next = &outs[i];
    if (out) f.out_parms = outs;
    if (script.local_defaults) default_locals(fn, locals);

    struct Depth {
        int& depth;
        explicit Depth(int& d) : depth(d) { ++depth; }
        ~Depth() { --depth; }
    } depth(depth_);
    if (depth_ > kMaxDepth) fail(&f, "script recursion limit");
    stats_.max_depth = std::max(stats_.max_depth, depth_);
    if (perf::exclusive_on || fn->fast_body || me_fast_paths_pending_) process_internal(f, result);
    else run_body<W>(f, result);
#ifndef ME_VITA
    if (trace_) trace_call(fn, self, locals, result);
#endif
    for (int i = 0; i < script.owning; ++i) {
        Property* p = script.owner()[i];
        prop_destroy(p, locals + p->offset);
    }
    skipped_optional_ = false;
}

template void Vm::run_body<4>(Frame& f, uint8_t* result);
#ifndef ME_VITA
template void Vm::run_body<8>(Frame& f, uint8_t* result);
#endif

// --- decoding -----------------------------------------------------------------

void DecodedSlot::reset() {
    std::free(script);
    script = nullptr;
}

void DecodedSlot::outdate() {
    if (script) script->serial = 0;
}

void Vm::free_retired() {
    for (DecodedScript* script : retired_) std::free(script);
    retired_.clear();
    decoded_stats_.retired = 0;
}

void Vm::forget_decoded() {
    static uint32_t serial = 0;
    // A script made for an older number is dropped when it runs again.
    decoded_serial_ = ++serial;
}

void Vm::bind_decoded(Frame& f, Struct* node) {
    // The detailed profile times every operator on the original path.
    if (perf::on) return;
    DecodedScript* script = node->decoded.script;
    if (!script || script->serial != decoded_serial_) {
        if (node->decoded.runs == UINT8_MAX || ++node->decoded.runs < kRunsBeforeDecoding) return;
        if (!decode(node)) {
            node->decoded.runs = UINT8_MAX;  // it stays in its original form
            return;
        }
        script = node->decoded.script;
    }
    f.raw = f.code;
    f.code = script->code();
}

namespace {

// What a read of the variable copies, following copy_var().
enum class Copy : uint8_t { Four, Eight, One, Twelve, Any };

Copy copy_of(const Property* p) {
    if (p->array_dim > 1) return Copy::Any;
    switch (p->pk) {
    case PropKind::Int:
    case PropKind::Float: return p->elem_size == 4 ? Copy::Four : Copy::Any;
    case PropKind::Name: return p->elem_size == 8 ? Copy::Eight : Copy::Any;
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component:
        if (p->elem_size != int32_t(sizeof(void*))) return Copy::Any;
        return kPointerIs4 ? Copy::Four : Copy::Eight;
    case PropKind::Byte: return p->elem_size == 1 ? Copy::One : Copy::Any;
    case PropKind::Struct: {
        const auto* type = prop_struct_type(p);
        return type && static_cast<const ScriptStruct*>(type)->trivial_copy && type->props_size == 12 &&
               p->elem_size == 12 ? Copy::Twelve : Copy::Any;
    }
    default: return Copy::Any;
    }
}

bool is_scalar4(const Property* p) {
    return copy_of(p) == Copy::Four && (p->pk == PropKind::Int || p->pk == PropKind::Float);
}

bool is_bool(const Property* p) {
    return p->pk == PropKind::Bool && p->elem_size == 4 && p->array_dim <= 1;
}

// The names whose stores note_collision_write() reports.
bool reports_collision(const Property* p) {
    static const uint32_t reported[] = {
        names().make("CollideActors").index, names().make("bCollideActors").index,
        names().make("bWorldGeometry").index, names().make("CollisionComponent").index};
    return std::find(std::begin(reported), std::end(reported), p->name.index) != std::end(reported) || stops_a_sweep(p);
}

struct Operator {
    uint8_t index;  // of the native in Core.Object
    Op op;
    const char* name;
};
constexpr Operator kOperators[] = {
    {114, Op::EqualObject, "EqualEqual_ObjectObject"}, {119, Op::NotEqualObject, "NotEqual_ObjectObject"},
    {129, Op::Not, "Not_PreBool"}, {130, Op::And, "AndAnd_BoolBool"}, {132, Op::Or, "OrOr_BoolBool"},
    {146, Op::AddInt, "Add_IntInt"}, {147, Op::SubtractInt, "Subtract_IntInt"},
    {150, Op::LessInt, "Less_IntInt"}, {151, Op::GreaterInt, "Greater_IntInt"},
    {152, Op::LessEqualInt, "LessEqual_IntInt"}, {153, Op::GreaterEqualInt, "GreaterEqual_IntInt"},
    {154, Op::EqualInt, "EqualEqual_IntInt"}, {155, Op::NotEqualInt, "NotEqual_IntInt"},
    {169, Op::NegateFloat, "Subtract_PreFloat"}, {171, Op::MultiplyFloat, "Multiply_FloatFloat"},
    {172, Op::DivideFloat, "Divide_FloatFloat"}, {174, Op::AddFloat, "Add_FloatFloat"}, {175, Op::SubtractFloat, "Subtract_FloatFloat"},
    {176, Op::LessFloat, "Less_FloatFloat"}, {177, Op::GreaterFloat, "Greater_FloatFloat"},
    {178, Op::LessEqualFloat, "LessEqual_FloatFloat"}, {179, Op::GreaterEqualFloat, "GreaterEqual_FloatFloat"},
    {180, Op::EqualFloat, "EqualEqual_FloatFloat"}, {181, Op::NotEqualFloat, "NotEqual_FloatFloat"},
    {182, Op::MultiplyEqualFloat, "MultiplyEqual_FloatFloat"}, {184, Op::AddEqualFloat, "AddEqual_FloatFloat"},
    {185, Op::SubtractEqualFloat, "SubtractEqual_FloatFloat"}, {186, Op::AbsFloat, "Abs"},
    {242, Op::EqualBool, "EqualEqual_BoolBool"}, {243, Op::NotEqualBool, "NotEqual_BoolBool"},
};

// Operations that value() finishes without a result buffer, and that always
// give a value. A None context can leave the buffer alone, so it is not one.
bool gives_value(const uint8_t* at) {
    if (*at == EX_PrimitiveCast) return at[1] == 0x3A || (at[1] == 0x3F && gives_value(at + 2));
    switch (*at) {
    case EX_IntConst: case EX_FloatConst: case EX_IntConstByte:
    case EX_IntZero: case EX_IntOne: case EX_True: case EX_False:
    case Op::Local4: case Op::Instance4: case Op::BoolLocal: case Op::BoolInstance:
    case Op::Member4: case Op::MemberOfLocal4: case Op::MemberOfInstance4: return true;
    default: break;
    }
    for (const auto& entry : kOperators) if (*at == entry.op) return true;
    return false;
}

}  // namespace

template <int W>
bool Vm::decode_as(Struct* node) {
    const auto& raw = node->script;
    struct Token { int32_t at; uint8_t token; };
    std::vector<Token> tokens;
    std::vector<int64_t> targets;
    bool plain = true;
    ScriptVisitor visitor;
    visitor.on_token = [&](int32_t at, uint8_t token) { tokens.push_back({at, token}); };
    visitor.on_branch = [&](int32_t, int64_t target, int32_t) { targets.push_back(target); };
    if (raw.empty() || !walk_script(*node, visitor, nullptr)) return false;
    // The decoded loop does not test for the end of the code. It must end with
    // a token that stops the run, and a jump must land on a token.
    if (tokens.empty() || (tokens.back().token != EX_EndOfScript && tokens.back().token != EX_LabelTable))
        return false;
    for (int64_t target : targets) {
        const auto it = std::lower_bound(tokens.begin(), tokens.end(), target,
                                         [](const Token& t, int64_t value) { return t.at < value; });
        plain = plain && it != tokens.end() && it->at == target;
    }
    if (!plain) return false;

    DecodedScript head;
    head.serial = decoded_serial_;
    head.size = int32_t(raw.size());
    std::vector<DecodedParm> parms;
    std::vector<Property*> owning;
    if (node->kind == ObjKind::Function) {
        const auto* fn = static_cast<const Function*>(node);
        // Script skips a function without a body, even one that an event of the engine runs.
        if ((fn->func_flags & FUNC_Defined) && !(fn->func_flags & FUNC_Native) && !calls_slow) head.width = W;
        head.frame = int32_t((size_t(std::max(fn->props_size, 0)) + 15) & ~size_t(15));
        for (Property* p : fn->own_props) {
            const bool parm = p->prop_flags & CPF_Parm, returned = p->prop_flags & CPF_ReturnParm;
            const auto* type = p->pk == PropKind::Struct ? static_cast<const ScriptStruct*>(p->ref) : nullptr;
            const bool defaults = type && !type->defaults.empty();
            if (parm && !returned) {
                const bool out = p->prop_flags & CPF_OutParm, optional = p->prop_flags & CPF_OptionalParm;
                parms.push_back({p, p->offset, uint8_t((!out && (is_scalar4(p) || is_bool(p)) ? DecodedParm::Four : 0) |
                                                       (out ? DecodedParm::Out : 0) |
                                                       (optional ? DecodedParm::Optional : 0) |
                                                       (defaults ? DecodedParm::Defaults : 0) |
                                                       (prop_requires_destroy(p) ? DecodedParm::Owns : 0))});
                head.outs += out;
            } else if (!parm && defaults && (fn->func_flags & FUNC_HasDefaults)) {
                head.local_defaults = true;
            }
            // What call_function destroys when the call is over.
            if (fn->has_owning_locals && !returned && prop_requires_destroy(p) &&
                !((p->prop_flags & CPF_OutParm) && !(p->prop_flags & CPF_OptionalParm))) owning.push_back(p);
        }
        head.parms = uint16_t(parms.size());
        head.owning = uint16_t(owning.size());
    }
    auto* memory = static_cast<DecodedScript*>(std::malloc(head.bytes()));
    if (!memory) return false;
    new (memory) DecodedScript(head);
    std::copy(parms.begin(), parms.end(), memory->parm());
    std::copy(owning.begin(), owning.end(), memory->owner());
    uint8_t* const code = memory->code();
    std::memcpy(code, raw.data(), raw.size());

    const auto object_at = [&](int32_t at, ObjKind kind) -> Object* {
        Object* o = lk_.object(mem_u32(raw.data() + at));
        return o && o->kind == kind && !(o->lifetime & (kMayLeave | kMayDie)) ? o : nullptr;
    };
    const auto property_at = [&](int32_t at) -> Property* {
        auto* p = static_cast<Property*>(object_at(at, ObjKind::Property));
        return p && !p->synthesized && p->offset >= 0 && p->size() >= 0 ? p : nullptr;
    };
    const auto put = [&](int32_t at, Op op) { code[at] = uint8_t(op); };
    const auto is = [&](int32_t at, Op op) { return code[at] == uint8_t(op); };
    size_t original = 0;

    // Backwards: the operand of a joined token is decoded before the token.
    for (auto it = tokens.rbegin(); it != tokens.rend(); ++it) {
        const int32_t at = it->at;
        switch (it->token) {
        case EX_LocalVariable:
        case EX_InstanceVariable:
        case EX_LocalOutVariable: {
            put(at, Op::Original);
            Property* p = property_at(at + 1);
            const bool instance = it->token == EX_InstanceVariable;
            if (!p || (instance && (p->header != HeaderProperty::None ||
                                    (p->pk == PropKind::Array && p->name == output_links_name_)))) break;
            if (!Operand<W>::store(code + at + 1, p)) break;
            if (it->token == EX_LocalOutVariable) { put(at, Op::OutVariable); break; }
            switch (copy_of(p)) {
            case Copy::Four: put(at, instance ? Op::Instance4 : Op::Local4); break;
            case Copy::Eight: put(at, instance ? Op::Instance8 : Op::Local8); break;
            case Copy::One: put(at, instance ? Op::Instance1 : Op::Local1); break;
            case Copy::Twelve: put(at, instance ? Op::Instance12 : Op::Local12); break;
            case Copy::Any: put(at, instance ? Op::InstanceAny : Op::LocalAny); break;
            }
            break;
        }
        case EX_BoolVariable: {
            const bool instance = is(at + 1, Op::InstanceAny);
            if ((instance || is(at + 1, Op::LocalAny)) &&
                is_bool(Operand<W>::template load<Property>(code + at + 2)))
                put(at, instance ? Op::BoolInstance : Op::BoolLocal);
            break;
        }
        case EX_Let: {
            const bool instance = raw[at + 1] == EX_InstanceVariable;
            if ((!instance && raw[at + 1] != EX_LocalVariable) || is(at + 1, Op::Original)) break;
            const auto* p = Operand<W>::template load<Property>(code + at + 2);
            if (p->watched || ((p->pk == PropKind::Object || p->pk == PropKind::Component) && reports_collision(p))) break;
            const bool four = is_scalar4(p) && gives_value(code + at + 2 + W);
            if (four) put(at, instance ? Op::LetInstance4 : Op::LetLocal4);
            else if (!instance) put(at, Op::LetLocal);
            break;
        }
        case EX_LetBool: {
            const bool instance = is(at + 1, Op::BoolInstance);
            if (!instance && !is(at + 1, Op::BoolLocal)) break;
            const auto* p = Operand<W>::template load<Property>(code + at + 3);
            if (p->watched || reports_collision(p)) break;
            put(at, instance ? Op::LetBoolInstance : Op::LetBoolLocal);
            break;
        }
        case EX_StructMember: {
            put(at, Op::Original);
            Property* member = property_at(at + 1);
            Object* type = object_at(at + 1 + W, ObjKind::ScriptStruct);
            const bool copy = raw[at + 1 + 2 * W] != 0;
            if (!member || !type || copy || !Operand<W>::store(code + at + 1, member)) break;
            if (!is_scalar4(member)) { put(at, Op::MemberAny); break; }
            const int32_t base = at + 3 + 2 * W;
            const bool known = !is(base, Op::Original);
            put(at, known && raw[base] == EX_LocalVariable ? Op::MemberOfLocal4
                    : known && raw[base] == EX_InstanceVariable ? Op::MemberOfInstance4 : Op::Member4);
            break;
        }
        case EX_FinalFunction: {
            Object* fn = object_at(at + 1, ObjKind::Function);
            const bool native = fn && (static_cast<Function*>(fn)->func_flags & FUNC_Native) && !context_slow;
            put(at, !fn || !Operand<W>::store(code + at + 1, fn) ? Op::Original : native ? Op::CallNative : Op::CallAddress);
            break;
        }
        case EX_DynamicCast: {
            Object* type = object_at(at + 1, ObjKind::Class);
            put(at, type && Operand<W>::store(code + at + 1, type) ? Op::CastAddress : Op::Original);
            break;
        }
        case EX_ObjectConst: {
            Object* o = lk_.object(mem_u32(raw.data() + at + 1));
            const bool stays = o && !(o->lifetime & (kMayLeave | kMayDie));
            put(at, stays && Operand<W>::store(code + at + 1, o) ? Op::ObjectAddress : Op::Original);
            break;
        }
        case EX_Context:
            if (!context_slow) put(at, Op::ContextOf);
            break;
        case EX_VirtualFunction: {
            const Name name = mem_name(raw.data() + at + 1);
            if (context_slow || name.number) break;
            const uint32_t site = next_site_++ % kVirtualSites;
            std::memcpy(code + at + 5, &site, sizeof site);
            // The address may be the one of a site that is gone.
            if (virtual_cache_[site].site == code + at) virtual_cache_[site] = {};
            put(at, Op::CallName);
            break;
        }
        // These keep their number.
        case EX_Return: case EX_Jump: case EX_JumpIfNot: case EX_Case: case EX_Nothing:
        case EX_DynArrayElement: case EX_EndParmValue: case EX_EndFunctionParms: case EX_Self:
        case EX_Skip: case EX_GlobalFunction:
        case EX_IntConst: case EX_FloatConst: case EX_NameConst: case EX_ByteConst: case EX_IntZero:
        case EX_IntOne: case EX_True: case EX_False: case EX_NoObject: case EX_IntConstByte:
        case EX_IteratorPop: case EX_IteratorNext: case EX_DynArrayLength: case EX_PrimitiveCast:
        case EX_Conditional: case EX_DefaultParmValue: case EX_EmptyParmValue: case EX_EndOfScript:
            break;
        default:
            if (it->token < EX_ExtendedNative) {
                put(at, Op::Original);
                break;
            }
            for (const auto& entry : kOperators) {
                if (entry.index != it->token || !core_native_indices_.test(entry.index)) continue;
                const Function* fn = native_fn_by_index_[entry.index];
                if (fn && names().str(fn->name) == entry.name) put(at, entry.op);
            }
        }
        original += is(at, Op::Original);
    }
    ++decoded_stats_.scripts;
    decoded_stats_.bytes += memory->bytes();
    decoded_stats_.tokens += tokens.size();
    decoded_stats_.original += original;
    node->decoded.reset();
    node->decoded.script = memory;
    return true;
}

bool Vm::decode(Struct* node) {
    if (DecodedScript* old = node->decoded.script) {
        --decoded_stats_.scripts;
        decoded_stats_.bytes -= old->bytes();
        // An outer frame may run it: Vm::call frees it when no script runs.
        retired_.push_back(old);
        node->decoded.script = nullptr;
        ++decoded_stats_.retired;
    }
    bool done = false;
    // A script that can leave would take its copy along, but none is hot.
    if (!(node->lifetime & (kMayLeave | kMayDie))) {
        if (pc_script(node)) done = decode_as<4>(node);
#ifndef ME_VITA
        else done = decode_as<8>(node);
#endif
    }
    decoded_stats_.refused += !done;
    return done;
}

}  // namespace amr
