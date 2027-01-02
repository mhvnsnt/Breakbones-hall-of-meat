// Implementation of props.h: value copy, destruction, comparison, strings and
// dynamic-array storage for the runtime's own property layout (props.h).
//
// Every value operation works on a host-layout buffer whose bytes were laid out
// by Linker::link_struct: the property's `offset` picks the element, `elem_size`
// is the stride and `bool_mask` selects a bit inside a shared uint32 word.
// Copy operations are assignments into an already-valid destination: owned
// storage in dst is released first, and dst == src is a no-op.
#include "props.h"
#include "departures.h"
#include "host_checks.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace amr {

static bool can_reference(PropKind kind) {
    switch (kind) {
    case PropKind::Object: case PropKind::Component: case PropKind::Class:
    case PropKind::Delegate: case PropKind::Interface:
    case PropKind::Struct: case PropKind::Array: return true;
    default: return false;
    }
}

void ReferenceCleaner::append(Layout& out, const Property* field, size_t offset) {
    if (!field || !can_reference(field->pk)) return;
    const int32_t step = field->array_dim > 1 ? prop_element_stride(field) : 0;
    for (int32_t i = 0; i < field->array_dim; ++i, offset += step) {
        switch (field->pk) {
        case PropKind::Object: case PropKind::Component: case PropKind::Class:
            out.refs.push_back({offset, sizeof(Object*)});
            break;
        case PropKind::Delegate:
            out.refs.push_back({offset, sizeof(ScriptDelegate)});
            break;
        case PropKind::Interface:
            out.refs.push_back({offset, sizeof(ScriptInterface)});
            break;
        case PropKind::Struct:
            // Fixed subobjects share their owner's buffer. Flatten their
            // offsets, including static arrays of structs, at layout time.
            if (const auto* type = prop_struct_type(field))
                for (auto* sub : type->all_props) append(out, sub, offset + sub->offset);
            break;
        case PropKind::Array: {
            const auto* inner = prop_inner(field);
            if (!inner || !can_reference(inner->pk)) break;
            const auto stride = prop_element_stride(inner);
            if (stride > 0) out.arrays.push_back({offset, inner, stride});
            break;
        }
        default: break;
        }
    }
}

const ReferenceCleaner::Layout& ReferenceCleaner::layout_for(const Struct* s) {
    auto [it, inserted] = layouts_.try_emplace(s);
    if (inserted)
        for (const auto* p : s->all_props) append(it->second, p, p->offset);
    return it->second;
}

void ReferenceCleaner::visit(const Struct* s, const uint8_t* value, const Visitor& visitor) {
    if (s && value) scan(layout_for(s), value, [&](Object* target, const uint8_t*, size_t) {
        visitor(target);
    });
}

size_t ReferenceCleaner::clear(const Struct* s, uint8_t* value, const ObjectSet& dead) {
    size_t cleared = 0;
    if (s && value) scan(layout_for(s), value, [&](Object* target, uint8_t* slot, size_t bytes) {
        if (!dead.count(target)) return;
        std::memset(slot, 0, bytes);
        ++cleared;
    });
    return cleared;
}

bool ReferenceCleaner::clear_left(const Object* owner, const Struct* s, uint8_t* value) {
    bool holds = false;
    if (s && value) scan(layout_for(s), value, [&](Object* target, uint8_t* slot, size_t bytes) {
        if (target->lifetime & kLeft) std::memset(slot, 0, bytes);
        else holds |= can_outlive(owner, target);
    });
    return holds;
}

bool holds_references(const Property* p) {
    if (!p || !can_reference(p->pk)) return false;
    if (p->refers) return p->refers == 2;
    p->refers = 2;  // also ends the recursion of a struct holding an array of itself
    if (p->pk == PropKind::Array) {
        if (!holds_references(prop_inner(p))) p->refers = 1;
    } else if (p->pk == PropKind::Struct) {
        p->refers = 1;
        if (const auto* type = prop_struct_type(p))
            for (const auto* sub : type->all_props)
                if (sub != p && holds_references(sub)) p->refers = 2;
    }
    return p->refers == 2;
}

void note_store(Object* owner, const Property* p, const uint8_t* value) {
    if (!owner || !p || (owner->lifetime & kHolder)) return;
    switch (p->pk) {
    case PropKind::Object: case PropKind::Component: case PropKind::Class:
    case PropKind::Delegate: case PropKind::Interface: {
        Object* target;
        std::memcpy(&target, value, sizeof target);
        note_reference(owner, target);
        return;
    }
    case PropKind::Struct: case PropKind::Array:
        if (holds_references(p)) remember_references(owner);
        return;
    default: return;
    }
}

void struct_clear_references(const Struct* s, uint8_t* value, const ObjectSet& removed) {
    ReferenceCleaner{}.clear(s, value, removed);
}

namespace {
void remap_object(const Property* p, uint8_t* value,
                  const std::function<Object*(Object*)>& remap) {
    const int32_t stride = prop_element_stride(p);
    for (int32_t i = 0; i < p->array_dim; ++i) {
        uint8_t* entry = value + size_t(i) * stride;
        if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
            Object* original = nullptr;
            std::memcpy(&original, entry, sizeof original);
            Object* instance = remap(original);
            if (instance != original) std::memcpy(entry, &instance, sizeof instance);
        } else if (p->pk == PropKind::Struct) {
            struct_remap_objects(prop_struct_type(p), entry, remap);
        } else if (p->pk == PropKind::Array) {
            const Property* inner = prop_inner(p);
            const int32_t item_size = inner ? prop_element_stride(inner) : 0;
            const auto& array = *script_storage<ScriptArray>(entry);
            if (item_size > 0)
                for (int32_t j = 0; j < array.num; ++j)
                    remap_object(inner, static_cast<uint8_t*>(array.data) + size_t(j) * item_size, remap);
        }
    }
}
}

void struct_remap_objects(const Struct* s, uint8_t* value,
                          const std::function<Object*(Object*)>& remap) {
    if (!s || !value) return;
    for (Property* p : s->all_props) remap_object(p, value + p->offset, remap);
}

namespace {

constexpr int32_t P = int32_t(sizeof(void*));

inline int32_t align_up(int32_t v, int32_t a) { return (v + a - 1) / a * a; }

}  // namespace

// Stride of one element. The linker fills elem_size for every property it lays
// out; the fallbacks below only matter for properties built by hand (tests, and
// inner properties that were never linked).
int32_t prop_element_stride(const Property* p) {
    if (p->elem_size > 0) return p->elem_size;
    switch (p->pk) {
    case PropKind::Byte: return 1;
    case PropKind::Int:
    case PropKind::Float:
    case PropKind::Bool: return 4;
    case PropKind::Name: return 8;
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component:
    case PropKind::Map: return P;
    case PropKind::Interface: return 2 * P;
    case PropKind::Str:
    case PropKind::Array: return P + 8;
    case PropKind::Delegate: return align_up(P + 8, P);
    case PropKind::Struct:
        if (p->ref && p->ref->kind == ObjKind::ScriptStruct)
            return static_cast<const Struct*>(p->ref)->props_size;
        return 0;
    default: return 0;
    }
}

namespace {

inline ScriptArray* as_array(uint8_t* v) { return script_storage<ScriptArray>(v); }
inline const ScriptArray* as_array(const uint8_t* v) {
    return script_storage<ScriptArray>(v);
}
inline const ScriptDelegate* as_delegate(const uint8_t* v) {
    return script_storage<ScriptDelegate>(v);
}
inline const ScriptInterface* as_interface(const uint8_t* v) {
    return script_storage<ScriptInterface>(v);
}

void destroy_elem(const Property* p, uint8_t* v);

}  // namespace

// Struct type of a StructProperty, or null when the reference is missing.
Struct* prop_struct_type(const Property* p) {
    if (!p || !p->ref || p->ref->kind != ObjKind::ScriptStruct) return nullptr;
    return static_cast<Struct*>(p->ref);
}

// Property object holding an ArrayProperty's elements.
Property* prop_inner(const Property* p) {
    if (!p || !p->ref || p->ref->kind != ObjKind::Property) return nullptr;
    return static_cast<Property*>(p->ref);
}

// ---------------------------------------------------------------------------
// Strings and dynamic arrays.
// ---------------------------------------------------------------------------
std::string str_get(const ScriptArray& a) {
    if (!a.data || a.num <= 0) return std::string();
    const char* p = static_cast<const char*>(a.data);
    size_t n = size_t(a.num);
    while (n > 0 && p[n - 1] == '\0') --n;
    return std::string(p, n);
}

void str_set(ScriptArray& a, const std::string& s) {
    if (s.empty()) {
        array_free(a);
        return;
    }
    const int32_t want = int32_t(s.size()) + 1;
    array_resize(a, want, 1);
    if (a.num < want || !a.data) return;  // allocation failed; keep what we had
    char* p = static_cast<char*>(a.data);
    std::memcpy(p, s.data(), s.size());
    p[s.size()] = '\0';
}

#ifdef AMR_TEST_SWITCHES
thread_local void (*script_array_free)(void*) = std::free;
#endif

void array_free(ScriptArray& a) {
#ifdef AMR_TEST_SWITCHES
    if (a.data) script_array_free(a.data);
#else
    if (a.data) std::free(a.data);
#endif
    a.data = nullptr;
    a.num = 0;
    a.max = 0;
}

void array_resize(ScriptArray& a, int32_t n, int32_t elem_size) {
    if (n < 0) n = 0;
    if (elem_size < 0) elem_size = 0;
    const int32_t old = a.num;
    if (n > 0 && elem_size == 0) {
        // Opaque elements: the count is all that matters.
        a.num = n;
        a.max = std::max(a.max, n);
        return;
    }
    if (n > a.max || (n > 0 && !a.data)) {
        int32_t cap = a.max > 0 ? a.max : 4;
        while (cap < n) {
            if (cap > (INT32_MAX / 2)) {
                cap = n;
                break;
            }
            cap *= 2;
        }
        void* p = std::realloc(a.data, size_t(cap) * size_t(elem_size));
        if (!p) {
            // Out of memory: keep the old storage and drop the extra elements.
            a.num = std::min(n, a.max);
            return;
        }
        a.data = p;
        if (cap > a.max) {
            std::memset(static_cast<uint8_t*>(a.data) + size_t(a.max) * size_t(elem_size), 0,
                        size_t(cap - a.max) * size_t(elem_size));
        }
        a.max = cap;
    }
    if (n > old && a.data)
        std::memset(static_cast<uint8_t*>(a.data) + size_t(old) * size_t(elem_size), 0,
                    size_t(n - old) * size_t(elem_size));
    a.num = n;
}

// ---------------------------------------------------------------------------
// Element destruction.
// ---------------------------------------------------------------------------
namespace {

// Keep the recursive walk off the stack of every scalar/empty local.
// Object references, like numeric elements, own no storage themselves.
[[gnu::noinline]] void destroy_items(const Property* inner, ScriptArray& a) {
    const int32_t es = prop_element_stride(inner);
    if (es <= 0) return;
    for (int32_t i = 0; i < a.num; ++i)
        destroy_elem(inner, static_cast<uint8_t*>(a.data) + size_t(i) * size_t(es));
}

void array_destroy(const Property* p, ScriptArray& a) {
    if (a.data && a.num > 0) {
        const Property* inner = prop_inner(p);
        if (inner && prop_requires_destroy(inner)) destroy_items(inner, a);
    }
    array_free(a);
}

void destroy_elem(const Property* p, uint8_t* v) {
    switch (p->pk) {
    case PropKind::Str:
        array_free(*as_array(v));
        break;
    case PropKind::Array:
        array_destroy(p, *as_array(v));
        break;
    case PropKind::Struct:
        if (prop_requires_destroy(p))
            if (Struct* s = prop_struct_type(p)) struct_destroy(s, v);
        break;
    default:
        break;
    }
}

}  // namespace

void prop_destroy_elem(const Property* p, uint8_t* value) {
    if (!p || !value) return;
    destroy_elem(p, value);
    const int32_t es = prop_element_stride(p);
    if (es > 0) std::memset(value, 0, size_t(es));
}

// Keep the recursive/multiple-element case out of the scalar frame.
[[gnu::noinline]] static void destroy_owned(const Property* p, uint8_t* value, int32_t es, int32_t dim) {
    for (int32_t i = 0; i < dim; ++i) destroy_elem(p, value + size_t(i) * size_t(es));
    std::memset(value, 0, size_t(es) * size_t(dim));
}

void prop_destroy(const Property* p, uint8_t* value) {
    if (!p || !value) return;
    const int32_t es = prop_element_stride(p);
    if (es <= 0) return;
    const int32_t dim = p->array_dim > 1 ? p->array_dim : 1;
    // A single string or dynamic array is exactly its descriptor. Releasing
    // it already clears all three fields, including spare capacity.
    if (es == int32_t(sizeof(ScriptArray)) && dim == 1) {
        if (p->pk == PropKind::Array) return array_destroy(p, *as_array(value));
        if (p->pk == PropKind::Str) return array_free(*as_array(value));
    }
    if (prop_requires_destroy(p)) return destroy_owned(p, value, es, dim);
    std::memset(value, 0, size_t(es) * size_t(dim));
}

void struct_destroy(const Struct* s, uint8_t* value) {
    if (!s || !value) return;
    if (s->kind == ObjKind::ScriptStruct && static_cast<const ScriptStruct*>(s)->trivial_destroy) {
        if (s->props_size > 0) std::memset(value, 0, size_t(s->props_size));
        return;
    }
    // Scalar kinds cannot own storage: destroy_elem is a no-op for them, and a
    // class carries far more scalars than strings, arrays and structs.
    for (const Property* p : s->all_props) {
        if (!prop_requires_destroy(p)) continue;
        const int32_t es = prop_element_stride(p);
        if (es <= 0) continue;
        const int32_t dim = std::max(p->array_dim, 1);
        for (int32_t i = 0; i < dim; ++i)
            destroy_elem(p, value + p->offset + size_t(i) * size_t(es));
    }
    if (s->props_size > 0) std::memset(value, 0, size_t(s->props_size));
}

// ---------------------------------------------------------------------------
// Copy.
// ---------------------------------------------------------------------------
bool copy_slow = std::getenv("ME_COPY_SLOW") != nullptr;

// The copy of a struct as runs of plain bytes, with the strings and arrays
// between them. Nested structs are laid out flat. A run holds only bytes that
// belong to a property, so padding keeps what it had.
struct CopyPlan {
    struct Step {
        const Property* owned;  // Str or Array, else a run
        int32_t offset, bytes;
    };
    std::vector<Step> steps;
    size_t properties = 0;  // of the struct when the plan was made
    int32_t block = 0;      // the size of a struct that is one run from its start

    void run(int32_t at, int32_t bytes) {
        if (!steps.empty() && !steps.back().owned) {
            auto& last = steps.back();
            const int32_t end = last.offset + last.bytes;
            if (at >= last.offset && at <= end) {
                last.bytes = std::max(end, at + bytes) - last.offset;
                return;
            }
        }
        steps.push_back({nullptr, at, bytes});
    }
    // Follows struct_copy, prop_copy and copy_elem below.
    void add(const Property* p, int32_t at) {
        const int32_t es = prop_element_stride(p);
        if (es <= 0) return;
        if (p->array_dim <= 1 && es <= 8 && !prop_owns_memory(p)) return run(at, es);
        for (int32_t i = 0, dim = std::max(p->array_dim, 1); i < dim; ++i, at += es) {
            switch (p->pk) {
            case PropKind::Byte: run(at, 1); break;
            case PropKind::Int: case PropKind::Float: case PropKind::Name: case PropKind::Object:
            case PropKind::Class: case PropKind::Component: case PropKind::Map: run(at, es); break;
            case PropKind::Bool: run(at, 4); break;
            case PropKind::Interface: run(at, sizeof(ScriptInterface)); break;
            case PropKind::Delegate: run(at, sizeof(ScriptDelegate)); break;
            case PropKind::Str: case PropKind::Array: steps.push_back({p, at, 0}); break;
            case PropKind::Struct:
                if (const auto* child = prop_struct_type(p)) add(child, at);
                break;
            default: break;
            }
        }
    }
    void add(const Struct* s, int32_t at) {
        for (const Property* p : s->all_props)
            if (p->offset >= 0) add(p, at + p->offset);
    }
};

#if ME_HOST_CHECKS
// ME_CHECK_COPY=1 repeats each planned copy property by property.
static thread_local bool checking_copy = false;
static bool by_property() { return copy_slow || checking_copy; }
#else
static bool by_property() { return copy_slow; }
#endif

CopySlot::~CopySlot() { delete plan.load(std::memory_order_relaxed); }

namespace {

// Two threads that make the same plan keep the first one.
const CopyPlan* copy_plan(const Struct* s) {
    auto& slot = s->copy.plan;
    const auto* plan = slot.load(std::memory_order_acquire);
    if (plan && plan->properties == s->all_props.size()) return plan;
    auto fresh = std::make_unique<CopyPlan>();
    fresh->properties = s->all_props.size();
    fresh->add(s, 0);
    fresh->steps.shrink_to_fit();
    if (fresh->steps.size() == 1 && !fresh->steps[0].owned && !fresh->steps[0].offset)
        fresh->block = fresh->steps[0].bytes;
    const auto* made = fresh.get();
    if (slot.compare_exchange_strong(plan, made, std::memory_order_acq_rel, std::memory_order_acquire)) {
        delete plan;  // the properties of an unlinked fixture changed
        fresh.release();
        return made;
    }
    return plan;
}

bool plain_scalar(PropKind pk) {
    switch (pk) {
    case PropKind::Byte: case PropKind::Int: case PropKind::Float: case PropKind::Name:
    case PropKind::Object: case PropKind::Class: case PropKind::Component: return true;
    default: return false;
    }
}

void copy_elem(const Property* p, uint8_t* dst, const uint8_t* src);

void run_plan(const CopyPlan& plan, uint8_t* dst, const uint8_t* src) {
    for (const auto& step : plan.steps) {
        if (step.owned) copy_elem(step.owned, dst + step.offset, src + step.offset);
        else std::memcpy(dst + step.offset, src + step.offset, size_t(step.bytes));
    }
}

void copy_elem(const Property* p, uint8_t* dst, const uint8_t* src) {
    switch (p->pk) {
    case PropKind::Byte:
        *dst = *src;
        break;
    case PropKind::Int:
    case PropKind::Float:
    case PropKind::Name:
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component:
    case PropKind::Map:
        std::memcpy(dst, src, size_t(std::max(prop_element_stride(p), 1)));
        break;
    case PropKind::Bool: {
        const uint32_t mask = p->bool_mask ? p->bool_mask : 1u;
        uint32_t s = 0, d = 0;
        std::memcpy(&s, src, 4);
        std::memcpy(&d, dst, 4);
        d = (d & ~mask) | (s & mask);
        std::memcpy(dst, &d, 4);
        break;
    }
    case PropKind::Interface:
        std::memcpy(dst, src, 2 * P);
        break;
    case PropKind::Delegate:
        std::memcpy(dst, src, sizeof(ScriptDelegate));
        break;
    case PropKind::Str: {
        ScriptArray& d = *as_array(dst);
        const ScriptArray& s = *as_array(src);
        if (&d == &s) return;
        // The writer stores one NUL byte after the text and nothing else, which
        // is exactly what str_set("...") would produce; copying those bytes avoids
        // building a std::string per string property.
        if (s.data && s.num > 0) {
            const char* t = static_cast<const char*>(s.data);
            if (t[s.num - 1] == '\0' && (s.num == 1 || t[s.num - 2] != '\0')) {
                if (!d.data || d.max < s.num) array_resize(d, s.num, 1);
                if (d.data && d.max >= s.num) {
                    std::memcpy(d.data, s.data, size_t(s.num));
                    d.num = s.num;
                    return;
                }
            }
        }
        std::string text = str_get(s);
        str_set(d, text);
        break;
    }
    case PropKind::Array: {
        ScriptArray& d = *as_array(dst);
        const ScriptArray& s = *as_array(src);
        if (&d == &s) return;
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        if (!inner || es <= 0) {
            array_destroy(p, d);
            return;
        }
        if (d.data && d.data == s.data) return;  // the same storage: already equal
        int32_t n = std::min(s.num, s.max);
        if (n < 0 || (s.num > 0 && !s.data)) n = 0;
        // Release the destination's elements that the copy does not overwrite.
        const int32_t old = d.num;
        for (int32_t i = n; i < old; ++i)
            destroy_elem(inner, static_cast<uint8_t*>(d.data) + size_t(i) * size_t(es));
        array_resize(d, n, es);
        if (!by_property() && n > 0 && d.num > 0) {
            const int32_t count = std::min(n, d.num);
            auto* to = static_cast<uint8_t*>(d.data);
            const auto* from = static_cast<const uint8_t*>(s.data);
            if (plain_scalar(inner->pk)) {
                std::memcpy(to, from, size_t(count) * size_t(es));
                break;
            }
            const auto* type = inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
            if (type) {
                const auto& plan = *copy_plan(type);
                if (plan.block == es) std::memcpy(to, from, size_t(count) * size_t(es));
                else
                    for (int32_t i = 0; i < count; ++i) run_plan(plan, to + size_t(i) * size_t(es), from + size_t(i) * size_t(es));
                break;
            }
        }
        for (int32_t i = 0; i < n && i < d.num; ++i)
            copy_elem(inner, static_cast<uint8_t*>(d.data) + size_t(i) * size_t(es),
                      static_cast<const uint8_t*>(s.data) + size_t(i) * size_t(es));
        break;
    }
    case PropKind::Struct: {
        Struct* st = prop_struct_type(p);
        if (st) struct_copy(st, dst, src);
        break;
    }
    default:
        break;
    }
}

bool identical_elem(const Property* p, const uint8_t* a, const uint8_t* b) {
    switch (p->pk) {
    case PropKind::Bool:
        return bool_get(p, a) == bool_get(p, b);
    case PropKind::Str:
        return str_get(*as_array(a)) == str_get(*as_array(b));
    case PropKind::Array: {
        const ScriptArray& x = *as_array(a);
        const ScriptArray& y = *as_array(b);
        if (x.num != y.num) return false;
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        if (!inner || es <= 0) return x.num == 0;
        for (int32_t i = 0; i < x.num; ++i)
            if (!identical_elem(inner, static_cast<const uint8_t*>(x.data) + size_t(i) * size_t(es),
                                static_cast<const uint8_t*>(y.data) + size_t(i) * size_t(es)))
                return false;
        return true;
    }
    case PropKind::Struct: {
        Struct* st = prop_struct_type(p);
        return st ? struct_identical(st, a, b) : true;
    }
    case PropKind::Delegate:
        return as_delegate(a)->object == as_delegate(b)->object &&
               as_delegate(a)->function == as_delegate(b)->function;
    case PropKind::Interface:
        return as_interface(a)->object == as_interface(b)->object &&
               as_interface(a)->iface == as_interface(b)->iface;
    default: {
        const int32_t es = prop_element_stride(p);
        if (es <= 0) return true;
        return std::memcmp(a, b, size_t(es)) == 0;
    }
    }
}

}  // namespace

void prop_copy_elem(const Property* p, uint8_t* dst, const uint8_t* src) {
    if (!p || !dst || !src || dst == src) return;
    copy_elem(p, dst, src);
}

void prop_copy(const Property* p, uint8_t* dst, const uint8_t* src) {
    if (!p || !dst || !src || dst == src) return;
    const int32_t es = prop_element_stride(p);
    if (es <= 0) return;
    if (p->array_dim <= 1) {
        switch (p->pk) {
        case PropKind::Byte:
        case PropKind::Int:
        case PropKind::Float:
        case PropKind::Name:
        case PropKind::Object:
        case PropKind::Class:
        case PropKind::Component:
        case PropKind::Map:
            std::memcpy(dst, src, size_t(es));
            return;
        default:
            break;
        }
    }
    const int32_t dim = std::max(p->array_dim, 1);
    for (int32_t i = 0; i < dim; ++i)
        copy_elem(p, dst + size_t(i) * size_t(es), src + size_t(i) * size_t(es));
}

bool prop_identical_elem(const Property* p, const uint8_t* a, const uint8_t* b) {
    if (!p || !a || !b) return a == b;
    if (a == b) return true;
    return identical_elem(p, a, b);
}

void struct_copy_without(const Struct* s, uint8_t* dst, const uint8_t* src, const Property* left_out) {
    if (!s || !dst || !src || dst == src) return;
    if (!by_property()) {
        for (const auto& step : copy_plan(s)->steps) {
            if (!step.owned) std::memcpy(dst + step.offset, src + step.offset, size_t(step.bytes));
            else if (step.offset != left_out->offset) copy_elem(step.owned, dst + step.offset, src + step.offset);
        }
        return;
    }
    for (const Property* p : s->all_props)
        if (p != left_out && p->offset >= 0) prop_copy(p, dst + p->offset, src + p->offset);
}

#if ME_HOST_CHECKS
static void check_copy(const Struct* s, const uint8_t* dst, const uint8_t* src);
#endif

void struct_copy(const Struct* s, uint8_t* dst, const uint8_t* src) {
    if (!s || !dst || !src || dst == src) return;
    if (s->kind == ObjKind::ScriptStruct && static_cast<const ScriptStruct*>(s)->trivial_copy) {
        const uintptr_t a = reinterpret_cast<uintptr_t>(dst);
        const uintptr_t b = reinterpret_cast<uintptr_t>(src);
        const size_t size = size_t(s->props_size);
        // Keep memberwise ordering for overlapping script aliases.
        if ((a < b ? b - a : a - b) >= size) {
            if (size == 12) std::memcpy(dst, src, 12);
            else std::memcpy(dst, src, size);
            return;
        }
    }
    if (!by_property() && s->props_size > 0) {
        const uintptr_t a = reinterpret_cast<uintptr_t>(dst), b = reinterpret_cast<uintptr_t>(src);
        if ((a < b ? b - a : a - b) >= size_t(s->props_size)) {
            run_plan(*copy_plan(s), dst, src);
#if ME_HOST_CHECKS
            static const bool check = std::getenv("ME_CHECK_COPY") != nullptr;
            if (check) check_copy(s, dst, src);
#endif
            return;
        }
    }
    // A scalar property is a memcpy of its element size; only Str, Array and
    // Struct need the deep walk in prop_copy. Instancing copies a whole class
    // scope per object, so the inline case is the common one.
    for (const Property* p : s->all_props) {
        if (p->offset < 0) continue;
        const int32_t es = prop_element_stride(p);
        if (es <= 0) continue;
        if (p->array_dim <= 1 && es <= 8 && !prop_owns_memory(p)) {
            std::memcpy(dst + p->offset, src + p->offset, size_t(es));
            continue;
        }
        prop_copy(p, dst + p->offset, src + p->offset);
    }
}

#if ME_HOST_CHECKS
static void check_copy(const Struct* s, const uint8_t* dst, const uint8_t* src) {
    struct Audit {
        std::atomic<unsigned long long> copies{0};
        ~Audit() { std::fprintf(stderr, "ME_CHECK_COPY copies=%llu differences=0\n", copies.load()); }
    };
    static Audit audit;
    ++audit.copies;
    std::unique_ptr<uint8_t, decltype(&std::free)> value(static_cast<uint8_t*>(std::calloc(1, size_t(s->props_size))), &std::free);
    checking_copy = true;
    struct_copy(s, value.get(), src);
    checking_copy = false;
    if (!struct_identical(s, dst, value.get()))
        throw std::logic_error("planned copy of " + s->path() + " differs");
    struct_destroy(s, value.get());
}
#endif

bool struct_identical(const Struct* s, const uint8_t* a, const uint8_t* b) {
    if (!s) return true;
    if (a == b) return true;
    for (const Property* p : s->all_props)
        if (!prop_identical_elem(p, a + p->offset, b + p->offset)) return false;
    return true;
}

}  // namespace amr
