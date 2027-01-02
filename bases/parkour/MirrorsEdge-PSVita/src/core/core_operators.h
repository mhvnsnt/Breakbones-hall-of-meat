// Shared by the registered natives and the interpreter's unprofiled path.
#pragma once

#include <functional>

#include "detmath.h"
#include "vm.h"

namespace amr {

enum class CoreOp : uint8_t {
    None,
    Not_PreBool,
    AndAnd_BoolBool,
    OrOr_BoolBool,
    Greater_FloatFloat,
    Less_FloatFloat,
    LessEqual_FloatFloat,
    GreaterEqual_FloatFloat,
    EqualEqual_ObjectObject,
    NotEqual_ObjectObject,
    VSize,
};

namespace core_op {

template<class Compare>
inline void compare_float(Vm& vm, Frame& f, uint8_t* r, Compare compare) {
    const float a = vm.get_float(f);
    const float b = vm.get_float(f);
    vm.finish(f);
    if (r) put_bool(r, compare(a, b));
}

template<class Compare>
inline void compare_object(Vm& vm, Frame& f, uint8_t* r, Compare compare) {
    Object* a = vm.get_object(f);
    Object* b = vm.get_object(f);
    vm.finish(f);
    if (r) put_bool(r, compare(a, b));
}

// [A][EX_Skip W][B][EX_EndFunctionParms]. W covers B and the end token.
template<bool conjunction>
inline void short_circuit(Vm& vm, Frame& f, uint8_t* r) {
    const bool a = vm.get_bool(f);
    if (f.parm_buffer) {
        const bool b = vm.get_bool(f);
        if (r) put_bool(r, conjunction ? a && b : a || b);
        return;
    }
    if (f.code[f.ip] != EX_Skip) vm.fail(&f, conjunction ? "&& without EX_Skip" : "|| without EX_Skip");
    ++f.ip;
    const uint16_t skip = vm.read_u16(f);
    if (a == conjunction) {
        const bool b = vm.get_bool(f);
        if (r) put_bool(r, b);
        ++f.ip;
    } else {
        if (r) put_bool(r, !conjunction);
        f.ip += skip;
    }
}

inline void Not_PreBool(Vm& vm, Frame& f, uint8_t* r) {
    const bool a = vm.get_bool(f);
    vm.finish(f);
    if (r) put_bool(r, !a);
}
inline void AndAnd_BoolBool(Vm& vm, Frame& f, uint8_t* r) {
    short_circuit<true>(vm, f, r);
}
inline void OrOr_BoolBool(Vm& vm, Frame& f, uint8_t* r) {
    short_circuit<false>(vm, f, r);
}
inline void Greater_FloatFloat(Vm& vm, Frame& f, uint8_t* r) {
    compare_float(vm, f, r, std::greater<float>{});
}
inline void Less_FloatFloat(Vm& vm, Frame& f, uint8_t* r) {
    compare_float(vm, f, r, std::less<float>{});
}
inline void LessEqual_FloatFloat(Vm& vm, Frame& f, uint8_t* r) {
    compare_float(vm, f, r, std::less_equal<float>{});
}
inline void GreaterEqual_FloatFloat(Vm& vm, Frame& f, uint8_t* r) {
    compare_float(vm, f, r, std::greater_equal<float>{});
}
inline void EqualEqual_ObjectObject(Vm& vm, Frame& f, uint8_t* r) {
    compare_object(vm, f, r, std::equal_to<Object*>{});
}
inline void NotEqual_ObjectObject(Vm& vm, Frame& f, uint8_t* r) {
    compare_object(vm, f, r, std::not_equal_to<Object*>{});
}
inline void VSize(Vm& vm, Frame& f, uint8_t* r) {
    Vec3 a{};
    vm.get_struct(f, &a, sizeof a);
    vm.finish(f);
    if (r) put_float(r, detmath::sqrt(a.x * a.x + a.y * a.y + a.z * a.z));
}

}  // namespace core_op
}  // namespace amr
