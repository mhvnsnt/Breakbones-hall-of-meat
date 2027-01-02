// Property value storage. Layouts must match Linker::link_struct sizes:
//   Str, Array : ScriptArray  (pointer + 2 x int32)
//   Delegate   : ScriptDelegate (pointer + Name, padded to pointer alignment)
//   Interface  : ScriptInterface (2 pointers)
//   Object/Class/Component : Object*
//   Name : Name, Int/Float : 4 bytes, Byte : 1 byte, Bool : uint32 bitfield + mask
#pragma once

#include <cassert>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "objects.h"
#include "object_set.h"

namespace amr {

struct ScriptArray {
    void* data = nullptr;
    int32_t num = 0;
    int32_t max = 0;
};
// Strings are ScriptArrays of 8-bit chars. A non-empty string stores its
// terminating '\0' and num counts it (UE3 FString convention); empty is num 0.

struct ScriptDelegate {
    Object* object = nullptr;
    Name function;
};

struct ScriptInterface {
    Object* object = nullptr;
    void* iface = nullptr;
};

// Linked descriptors live in naturally aligned storage. Keep a reference to
// the actual descriptor: recursive operations can change its data or length.
template<class T>
inline T* script_storage(void* at) {
    assert(reinterpret_cast<uintptr_t>(at) % alignof(T) == 0);
    return static_cast<T*>(at);
}
template<class T>
inline const T* script_storage(const void* at) {
    assert(reinterpret_cast<uintptr_t>(at) % alignof(T) == 0);
    return static_cast<const T*>(at);
}

// Layout helpers. element_stride() is the property's elem_size, with a layout
// fallback for property objects that were never linked (hand-built tests);
// it returns 0 when the property can hold no value. Element stride, struct type
// of a StructProperty and element property of an ArrayProperty respectively.
int32_t prop_element_stride(const Property* p);
Struct* prop_struct_type(const Property* p);
Property* prop_inner(const Property* p);

// One element (element_index < array_dim) or the whole property.
void prop_destroy(const Property* p, uint8_t* value);                 // all elements
void prop_copy(const Property* p, uint8_t* dst, const uint8_t* src);  // all elements, deep
void prop_copy_elem(const Property* p, uint8_t* dst, const uint8_t* src);
bool prop_identical_elem(const Property* p, const uint8_t* a, const uint8_t* b);
void prop_destroy_elem(const Property* p, uint8_t* value);

// True when a value of this property kind can own heap memory and therefore
// needs the full destroy walk; scalar kinds only need zeroing, which the next
// owner of the storage does anyway.
inline bool prop_owns_memory(const Property* p) {
    return p && (p->pk == PropKind::Str || p->pk == PropKind::Array || p->pk == PropKind::Struct);
}

inline bool prop_requires_destroy(const Property* p) {
    if (p->pk != PropKind::Struct) return prop_owns_memory(p);
    return !p->ref || p->ref->kind != ObjKind::ScriptStruct ||
           !static_cast<const ScriptStruct*>(p->ref)->trivial_destroy;
}


// Boot experiment. Copy a struct or an object property by property.
extern bool copy_slow;

// Whole structs (all_props), value points at the struct's first byte.
void struct_copy(const Struct* s, uint8_t* dst, const uint8_t* src);
// The same without `left_out`, an array of `s` itself. The value at `dst` stays as it was.
void struct_copy_without(const Struct* s, uint8_t* dst, const uint8_t* src, const Property* left_out);
void struct_destroy(const Struct* s, uint8_t* value);
// GC reference fixup, including nested structs, arrays, interfaces and delegates.
// Build the reference layout once per type during a single unload. Layouts
// borrow linked metadata and must not survive a change of package set.
class ReferenceCleaner {
public:
    using Visitor = std::function<void(Object*)>;
    // Non-null targets only. Read the current values, including nested array contents.
    void visit(const Struct* s, const uint8_t* value, const Visitor& visitor);
    size_t clear(const Struct* s, uint8_t* value, const ObjectSet& dead);  // how many
    // Asks `clear` about each reference to an object of `dead`.
    template<class Clear>
    void clear_if(const Struct* s, uint8_t* value, const ObjectSet& dead, const Clear& clear) {
        if (s && value) scan(layout_for(s), value, [&](Object* target, uint8_t* slot, size_t bytes) {
            if (dead.count(target) && clear(target)) std::memset(slot, 0, bytes);
        });
    }
    // Clears what `owner` still holds of the objects marked kLeft. True when
    // one of the references that remain can leave before the owner does.
    bool clear_left(const Object* owner, const Struct* s, uint8_t* value);
    // Forget the layouts when classes were added or laid out again.
    void reset() { layouts_.clear(); }
private:
    struct Reference { size_t offset, bytes; };
    struct Array { size_t offset; const Property* inner; int32_t stride; };
    struct Layout {
        std::vector<Reference> refs;
        std::vector<Array> arrays;
    };
    static void append(Layout& out, const Property* field, size_t offset);
    const Layout& layout_for(const Struct* s);
    template<class Byte, class Action>
    void scan(const Layout& layout, Byte* value, const Action& action);
    std::unordered_map<const Object*, Layout> layouts_;
};

template<class Byte, class Action>
void ReferenceCleaner::scan(const Layout& layout, Byte* value, const Action& action) {
    // All supported reference records begin with the object pointer.
    // Interfaces and delegates must also lose the rest of the record.
    for (const auto& ref : layout.refs) {
        Object* target;
        std::memcpy(&target, value + ref.offset, sizeof target);
        if (target) action(target, value + ref.offset, ref.bytes);
    }
    for (const auto& field : layout.arrays) {
        const auto& a = *script_storage<ScriptArray>(value + field.offset);
        if (a.num <= 0 || !a.data) continue;
        // Defer dynamic element layouts so a recursive TArray of its
        // containing type terminates at the actual end of the data.
        auto [it, inserted] = layouts_.try_emplace(field.inner);
        if (inserted) append(it->second, field.inner, 0);
        const auto& item = it->second;  // stays valid across nested rehashes
        if (item.refs.empty() && item.arrays.empty()) continue;
        for (int32_t i = 0; i < a.num; ++i)
            scan(item, static_cast<Byte*>(a.data) + size_t(i) * field.stride, action);
    }
}

void struct_clear_references(const Struct* s, uint8_t* value, const ObjectSet& removed);
bool struct_identical(const Struct* s, const uint8_t* a, const uint8_t* b);
// Remap object and component references recursively through copied properties.
void struct_remap_objects(const Struct* s, uint8_t* value,
                          const std::function<Object*(Object*)>& remap);

// Bool helpers. A Bool property's storage is a uint32 shared with its packed
// neighbours; read and write through the mask.
inline bool bool_get(const Property* p, const uint8_t* value) {
    uint32_t v;
    std::memcpy(&v, value, 4);
    return (v & p->bool_mask) != 0;
}
inline void bool_set(const Property* p, uint8_t* value, bool b) {
    uint32_t v;
    std::memcpy(&v, value, 4);
    v = b ? (v | p->bool_mask) : (v & ~p->bool_mask);
    std::memcpy(value, &v, 4);
}

// Strings.
std::string str_get(const ScriptArray& a);
void str_set(ScriptArray& a, const std::string& s);
#ifdef AMR_TEST_SWITCHES
// Observe actual deallocations in one test thread, including nested elements.
extern thread_local void (*script_array_free)(void*);
#endif
void array_free(ScriptArray& a);  // frees storage only; callers destroy elements first
// Resizes keeping the first min(old, n) elements; new bytes are zeroed.
void array_resize(ScriptArray& a, int32_t n, int32_t elem_size);

}  // namespace amr
