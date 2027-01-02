// Decoded scripts: a second copy of a function's bytecode for the interpreter.
//
// The copy has the same length and the same offsets as Struct::script. Jump
// targets, Frame::ip, state code positions and the "@ip" of an error therefore
// mean the same thing in both, and natives read their arguments through the
// same interface. Two things differ:
//
// - a property, function, class or object operand is the address of the object
//   instead of its number;
// - the token says what the operand is, e.g. "local variable of four bytes",
//   or stands for a token and the one that follows it.
//
// A token without a decoded form becomes Op::Original. Its operands stay as
// they are and the interpreter takes the token from Struct::script.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "objects.h"

namespace amr {

// Values below 0x60 that the interpreter compares with raw tokens (EX_Case,
// EX_Skip, EX_EndFunctionParms...) keep their number and are not listed here.
// The others are free for new operations: a token that has them is Original.
namespace decoded {
enum Op : uint8_t {
    Original = 0x02,
    // Variables, by storage and by what a read copies.
    Local4 = 0x00,
    Local8 = 0x03,
    Local1 = 0x05,
    Local12 = 0x09,
    LocalAny = 0x0C,
    Member4 = 0x0D,
    Instance4 = 0x01,
    Instance8 = 0x11,
    Instance1 = 0x12,
    Instance12 = 0x13,
    InstanceAny = 0x1F,
    OutVariable = 0x48,
    MemberAny = 0x35,
    // Two or three tokens in one.
    BoolLocal = 0x22,
    BoolInstance = 0x23,
    MemberOfLocal4 = 0x29,
    MemberOfInstance4 = 0x2B,
    LetLocal4 = 0x32,
    LetLocal = 0x33,
    LetInstance4 = 0x34,
    LetBoolLocal = 0x39,
    LetBoolInstance = 0x3B,
    // Operands that are objects.
    ObjectAddress = 0x20,
    CallAddress = 0x1C,
    CastAddress = 0x2E,
    // A context, a call by name and a call of a native, without a detour through run().
    ContextOf = 0x1A,
    CallName = 0x08,  // the number of the name is 0: its place holds the entry of the site
    CallNative = 0x0E,
    // Operators of Core.Object with the same meaning in every package.
    Not = 0x3C,
    And = 0x3D,
    Or = 0x3E,
    MultiplyFloat = 0x3F,
    DivideFloat = 0x40,
    AddFloat = 0x41,
    SubtractFloat = 0x42,
    NegateFloat = 0x43,
    AbsFloat = 0x44,
    LessFloat = 0x46,
    GreaterFloat = 0x47,
    LessEqualFloat = 0x4B,
    GreaterEqualFloat = 0x4C,
    EqualFloat = 0x4D,
    NotEqualFloat = 0x4E,
    AddInt = 0x4F,
    SubtractInt = 0x50,
    LessInt = 0x51,
    GreaterInt = 0x52,
    LessEqualInt = 0x54,
    GreaterEqualInt = 0x55,
    EqualInt = 0x56,
    NotEqualInt = 0x57,
    EqualObject = 0x58,
    NotEqualObject = 0x59,
    EqualBool = 0x5A,
    NotEqualBool = 0x5B,
    MultiplyEqualFloat = 0x5C,
    AddEqualFloat = 0x5D,
    SubtractEqualFloat = 0x5E,
};
}  // namespace decoded
using decoded::Op;

// One parameter of a function, in the order of the arguments.
struct DecodedParm {
    enum : uint8_t { Four = 1, Out = 2, Optional = 4, Defaults = 8, Owns = 16 };
    Property* property;
    int32_t offset;
    uint8_t flags;  // Four: a plain int, float or bool. Defaults: a struct type that has some.
                    // Owns: holds memory of its own
};

// One block of memory: this, the parameters, the locals to destroy, the code.
// The first parameter and the following owner pointers need pointer alignment
// even when the script uses four-byte object operands on a 64-bit host.
struct alignas(DecodedParm) DecodedScript {
    uint32_t serial = 0;  // of the interpreter state it was made for, see Vm::forget_decoded
    int32_t size = 0;     // bytes of code
    int32_t frame = 0;    // bytes of locals, rounded as Vm::alloc_locals does
    uint8_t width = 0;    // of an object operand, 0 when script may not call it through this
    bool local_defaults = false;  // a local struct starts with the defaults of its type
    uint16_t parms = 0, outs = 0, owning = 0;
    DecodedParm* parm() { return reinterpret_cast<DecodedParm*>(this + 1); }
    Property** owner() { return reinterpret_cast<Property**>(parm() + parms); }
    uint8_t* code() { return reinterpret_cast<uint8_t*>(owner() + owning); }
    size_t bytes() const { return sizeof *this + parms * sizeof(DecodedParm) + owning * sizeof(Property*) + size_t(size); }
};

// Where an address goes in an operand of W bytes. A 64-bit host has only four
// bytes in PC code: it stores the distance to a base, in units of eight bytes.
template <int W>
struct Operand {
    static constexpr bool direct = W >= int(sizeof(void*));
    static inline uintptr_t base = 0;
    static bool store(uint8_t* at, const Object* object) {
        const auto address = reinterpret_cast<uintptr_t>(object);
        if constexpr (direct) {
            std::memcpy(at, &address, sizeof address);
        } else {
            if (!base) base = address;
            const auto distance = intptr_t(address - base);
            const auto units = int32_t(distance >> 3);
            if ((distance & 7) || intptr_t(units) * 8 != distance) return false;
            std::memcpy(at, &units, sizeof units);
        }
        return true;
    }
    template <class T>
    static T* load(const uint8_t* at) {
        if constexpr (direct) {
            uintptr_t address;
            std::memcpy(&address, at, sizeof address);
            return static_cast<T*>(reinterpret_cast<Object*>(address));
        } else {
            int32_t units;
            std::memcpy(&units, at, sizeof units);
            return static_cast<T*>(reinterpret_cast<Object*>(base + (intptr_t(units) * 8)));
        }
    }
};

}  // namespace amr
