// Helpers of the interpreter shared by its two paths (vm.cpp, vm_decoded.cpp).
#pragma once

#include <algorithm>
#include <cstring>
#include <vector>

#include "actor_collision.h"
#include "core_operators.h"
#include "departures.h"
#include "vm.h"

namespace amr {
namespace vm_detail {

inline bool pc_script(const Struct* node) {
    return node && node->package && node->package->summary().is_me();
}

// v536 emits DynamicCast, with a single object result, even for an
// interface receiver (e.g. TdPhysicsMove.ChangeMovementState). An
// implemented interface isn't part of the controller's class hierarchy.
inline bool dynamic_cast_matches(Object* object, const Class* target) {
    if (object->is_a(target)) return true;
    constexpr uint32_t class_interface = 0x4000;
    if (!(target->class_flags & class_interface)) return false;
    for (auto* type = object->cls; type; type = type->super_class()) {
        for (const auto& entry : type->interfaces) {
            if (!entry.first || entry.first->kind != ObjKind::Class) continue;
            auto* iface = static_cast<Class*>(entry.first);
            for (; iface; iface = iface->super_class())
                if (iface == target) return true;
        }
    }
    return false;
}

constexpr int kMaxDepth = 250;  // UE3 limit on script recursion is of the same order
constexpr size_t kStackBytes = 1u << 20;
constexpr int32_t P = int32_t(sizeof(void*));

// RAII temporary for a property value (zeroed, destroyed on scope exit).
// Values up to 64 bytes (the common int/float/name/vector/rotator cases) stay
// on the stack; only larger structs and strings touch the allocator.
struct Temp {
    Property* p;
    uint8_t small[64];
    std::vector<uint8_t> buf;
    uint8_t* ptr = small;
    Temp(Property* prop, int32_t bytes) : p(prop) {
        const size_t need = size_t(std::max(bytes, 16));
        if (need <= sizeof small) {
            std::memset(small, 0, need);
        } else {
            buf.assign(need, 0);
            ptr = buf.data();
        }
    }
    ~Temp() {
        if (p) prop_destroy(p, ptr);
    }
    uint8_t* data() { return ptr; }
};

// A parameter block sized once; small blocks stay inline, as in World::event.
struct SmallBuf {
    uint8_t small[256];
    std::vector<uint8_t> heap;
    uint8_t* data = small;
    explicit SmallBuf(int32_t bytes) {
        const size_t need = size_t(std::max(bytes, 16));
        if (need <= sizeof small) {
            std::memset(small, 0, need);
        } else {
            heap.assign(need, 0);
            data = heap.data();
        }
    }
};

// Out-parameter list for one call: the first 16 entries live in the frame,
// only a function with more out parameters allocates.
struct OutList {
    OutParm small[16];
    std::vector<OutParm> heap;
    OutParm* data = small;
    size_t n = 0;
    explicit OutList(size_t capacity) {
        if (capacity > 16) {
            heap.resize(capacity);
            data = heap.data();
        }
    }
    void push(Property* p, uint8_t* addr) { data[n++] = OutParm{p, addr, nullptr}; }
    OutParm* head() {
        for (size_t i = 0; i + 1 < n; ++i) data[i].next = &data[i + 1];
        return n ? data : nullptr;
    }
};

struct StrTemp {
    ScriptArray a;
    ~StrTemp() { array_free(a); }
    uint8_t* data() { return reinterpret_cast<uint8_t*>(&a); }
};

// Interpreter-local inline forms for the hottest trivial Core operators.
// Values 0x80+ cannot collide with the shared CoreOp enumerators. They are
// installed only while register_core_natives binds the canonical Core.Object
// implementations; a later register_native replacement keeps the ordinary
// function-pointer path.
constexpr int InlineMultiplyFloat = 0x80;
constexpr int InlineAddFloat = 0x81;
constexpr int InlineSubtractFloat = 0x82;
constexpr int InlineEqualFloat = 0x83;
constexpr int InlineNotEqualFloat = 0x84;
constexpr int InlineEqualInt = 0x85;
constexpr int InlineNotEqualInt = 0x86;
constexpr int InlineGreaterInt = 0x87;
constexpr int InlineLessInt = 0x88;
constexpr int InlineLessEqualInt = 0x89;
constexpr int InlineGreaterEqualInt = 0x8a;
constexpr int InlineMultiplyEqualFloat = 0x8b;
constexpr int InlineAddEqualFloat = 0x8c;
constexpr int InlineSubtractEqualFloat = 0x8d;
constexpr int InlineAddVector = 0x8e;
constexpr int InlineSubtractVector = 0x8f;
constexpr int InlineMultiplyVectorFloat = 0x90;
constexpr int InlineMultiplyFloatVector = 0x91;
constexpr int InlineMultiplyVector = 0x92;
constexpr int InlineEqualBool = 0x93;
constexpr int InlineNotEqualBool = 0x94;
constexpr int InlineSubtractPreFloat = 0x95;
constexpr int InlineAbs = 0x96;
constexpr int InlineSquare = 0x97;

inline Vec3 inline_vec(Vm& vm, Frame& f) {
    Vec3 v{};
    vm.get_struct(f, &v, sizeof v);
    return v;
}

// The callee may store through this address without naming the owner.
inline void lend(Object* owner, const Property* p) {
    if (owner && !(owner->lifetime & kHolder) && holds_references(p)) remember_references(owner);
}

// Copies a variable's value into an expression result. Scalars (the common
// int, float, name and object reads) are a memcpy; only bool bitfields,
// strings, arrays, structs and delegates need the full copy.
inline void copy_var(const Property* p, uint8_t* dst, const uint8_t* src) {
    if (p->array_dim <= 1) {
        switch (p->pk) {
        case PropKind::Int:
        case PropKind::Float:
            if (p->elem_size == 4) { std::memcpy(dst, src, 4); return; }
            break;
        case PropKind::Name:
            if (p->elem_size == 8) { std::memcpy(dst, src, 8); return; }
            break;
        case PropKind::Object:
        case PropKind::Class:
        case PropKind::Component:
            if (p->elem_size == sizeof(void*)) { std::memcpy(dst, src, sizeof(void*)); return; }
            break;
        case PropKind::Byte:
            if (p->elem_size == 1) { *dst = *src; return; }
            break;
        case PropKind::Bool:
            if (p->elem_size == 4) {
                const uint32_t mask = p->bool_mask ? p->bool_mask : 1u;
                uint32_t sv = 0, dv = 0;
                std::memcpy(&sv, src, 4);
                std::memcpy(&dv, dst, 4);
                dv = (dv & ~mask) | (sv & mask);
                std::memcpy(dst, &dv, 4);
                return;
            }
            prop_copy(p, dst, src);
            return;
        case PropKind::Struct:
            if (dst == src) return;
            if (Struct* type = prop_struct_type(p);
                type && type->kind == ObjKind::ScriptStruct &&
                static_cast<ScriptStruct*>(type)->trivial_copy) {
                const uintptr_t a = reinterpret_cast<uintptr_t>(dst);
                const uintptr_t b = reinterpret_cast<uintptr_t>(src);
                const size_t size = size_t(type->props_size);
                if ((a < b ? b - a : a - b) >= size) {
                    std::memcpy(dst, src, size);
                    return;
                }
            }
            prop_copy(p, dst, src);
            return;
        case PropKind::Map:
            break;
        default:
            prop_copy(p, dst, src);
            return;
        }
        std::memcpy(dst, src, size_t(p->elem_size));
        return;
    }
    prop_copy(p, dst, src);
}
inline uint8_t* checked_prop_addr(Object* obj, const Property* p) {
    const int32_t limit = obj->props_size ? obj->props_size : (obj->cls ? obj->cls->props_size : 0);
    const int32_t bytes = p->size();
    return (p->offset >= 0 && bytes >= 0 && p->offset <= limit - bytes) ? obj->props + p->offset : nullptr;
}

// The other flags that decide what a sweep meets.
inline bool stops_a_sweep(const Property* p) {
    static const uint32_t flags[] = {
        names().make("bBlockActors").index, names().make("BlockActors").index, names().make("BlockNonZeroExtent").index,
        names().make("bBlockNPCOnly").index, names().make("bBlockingDesiredNPC").index, names().make("bPawnsOnly").index,
        names().make("bSkipBlockingCheckWithAlice").index, names().make("bSkipBlockingCheckWithOtherNPC").index,
        names().make("bSkipBlockingCheckWithDesiredBlockingVolumn").index, names().make("bIgnoreAIPawnBlockingVolumes").index,
        names().make("bStationary").index, names().make("bCollideWorld").index};
    return std::find(std::begin(flags), std::end(flags), p->name.index) != std::end(flags);
}

// The motion candidate snapshot keys on the writes that can flip its
// exclusions; the store opcodes report them here. Interned names compare by
// index, so non-collision stores require no string comparison.
inline void note_collision_write(const Property* p) {
    static const uint32_t collide = names().make("CollideActors").index;
    static const uint32_t bcollide = names().make("bCollideActors").index;
    static const uint32_t component = names().make("CollisionComponent").index;
    const uint32_t index = p->name.index;
    static const uint32_t geometry = names().make("bWorldGeometry").index;
    if (index == collide || index == bcollide || index == geometry || index == component)
        actor_collision_note_write();
    else if (!stops_a_sweep(p)) return;
    ++world_touches;
}

}  // namespace vm_detail
}  // namespace amr
