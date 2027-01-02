#include "checkpoint_reflection.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>

#include "names.h"
#include "props.h"

namespace amr {
namespace {

template<class T> T get(const uint8_t* addr) {
    T value;
    std::memcpy(&value, addr, sizeof value);
    return value;
}
template<class T> void put(uint8_t* addr, T value) {
    std::memcpy(addr, &value, sizeof value);
}

void write_element(CheckpointWriter& w, const Property* p, const uint8_t* a, unsigned depth);
void read_element(CheckpointReader& r, const Property* p, uint8_t* a,
                  const CheckpointResolve& resolve, unsigned depth);

template<class T, class F> void elements(const Property* p, T* addr, F fn) {
    for (int i = 0; i < p->array_dim; ++i) fn(addr + i * prop_element_stride(p));
}

void write_element(CheckpointWriter& w, const Property* p, const uint8_t* a, unsigned depth) {
    if (depth > 24) throw std::runtime_error("checkpoint property nesting");
    switch (p->pk) {
    case PropKind::Bool: w.byte(bool_get(p, a)); break;
    case PropKind::Byte: w.byte(*a); break;
    case PropKind::Int: case PropKind::Float: w.word(get<uint32_t>(a)); break;
    case PropKind::Str: w.text(str_get(get<ScriptArray>(a))); break;
    case PropKind::Name: {
        const auto n = get<Name>(a);
        w.text(n.none() ? "" : names().text(n.index));
        w.word(n.number);
        break;
    }
    case PropKind::Object: case PropKind::Class: case PropKind::Component: {
        Object* o = get<Object*>(a);
        w.text(o ? o->path() : "");
        break;
    }
    case PropKind::Struct: {
        const Struct* type = prop_struct_type(p);
        if (!type) throw std::runtime_error("missing checkpoint struct");
        for (auto* field : type->all_props)
            elements(field, a + field->offset, [&](const uint8_t* at) {
                write_element(w, field, at, depth + 1);
            });
        break;
    }
    case PropKind::Array: {
        const auto list = get<ScriptArray>(a);
        const auto* inner = prop_inner(p);
        const int stride = inner ? prop_element_stride(inner) : 0;
        if (list.num < 0 || list.num > 8192 || (list.num && (!list.data || stride <= 0)))
            throw std::runtime_error("invalid checkpoint property array");
        w.word(uint32_t(list.num));
        for (int i = 0; i < list.num; ++i)
            write_element(w, inner, static_cast<const uint8_t*>(list.data) + size_t(i) * stride, depth + 1);
        break;
    }
    default: throw std::runtime_error("unsupported checkpoint property kind");
    }
}
void read_element(CheckpointReader& r, const Property* p, uint8_t* a,
                  const CheckpointResolve& resolve, unsigned depth) {
    if (depth > 24) throw std::runtime_error("checkpoint property nesting");
    switch (p->pk) {
    case PropKind::Bool: bool_set(p, a, r.byte() != 0); break;
    case PropKind::Byte: *a = r.byte(); break;
    case PropKind::Int: case PropKind::Float: put(a, r.word()); break;
    case PropKind::Str: str_set(*reinterpret_cast<ScriptArray*>(a), r.text()); break;
    case PropKind::Name: {
        const auto name = r.text();
        const auto number = r.count(INT32_MAX);
        put(a, name.empty() ? Name{} : names().make(name, int32_t(number)));
        break;
    }
    case PropKind::Object: case PropKind::Class: case PropKind::Component: {
        const auto path = r.text();
        auto* o = path.empty() ? nullptr : resolve(path);
        put(a, p->pk == PropKind::Class && o && o->kind != ObjKind::Class ? nullptr : o);
        break;
    }
    case PropKind::Struct: {
        const auto* type = prop_struct_type(p);
        if (!type) throw std::runtime_error("missing checkpoint struct");
        for (auto* field : type->all_props)
            elements(field, a + field->offset, [&](uint8_t* at) {
                read_element(r, field, at, resolve, depth + 1);
            });
        break;
    }
    case PropKind::Array: {
        const auto n = r.count(8192);
        const auto* inner = prop_inner(p);
        const int stride = inner ? prop_element_stride(inner) : 0;
        if (stride <= 0 || n * uint64_t(stride) > kCheckpointMaxBytes)
            throw std::runtime_error("invalid checkpoint property array");
        prop_destroy_elem(p, a);
        auto& list = *reinterpret_cast<ScriptArray*>(a);
        array_resize(list, int32_t(n), stride);
        if (list.num != int32_t(n)) throw std::bad_alloc();
        for (unsigned i = 0; i < n; ++i)
            read_element(r, inner, static_cast<uint8_t*>(list.data) + size_t(i) * stride, resolve, depth + 1);
        break;
    }
    default: throw std::runtime_error("unsupported checkpoint property kind");
    }
}
template<class Key> void key_element(Key& w, const Property* p, const uint8_t* a, unsigned depth) {
    if (!w) return;
    if (!p || depth > 24) throw std::runtime_error("invalid checkpoint key descriptor");
    switch (p->pk) {
    case PropKind::Bool: w.byte(bool_get(p, a)); break;
    case PropKind::Byte: w.byte(*a); break;
    case PropKind::Int: case PropKind::Float: w.raw(a, 4); break;
    case PropKind::Name: w.raw(a, sizeof(Name)); break;
    case PropKind::Object: case PropKind::Class: case PropKind::Component:
        w.raw(a, sizeof(Object*)); break;
    case PropKind::Str: {
        const auto v = get<ScriptArray>(a);
        const auto n = v.num > 0 && v.data ? size_t(v.num) : 0;
        w.word(uint32_t(n));
        w.raw(static_cast<const uint8_t*>(v.data), n);
        break;
    }
    case PropKind::Array: {
        const auto v = get<ScriptArray>(a);
        const auto* inner = prop_inner(p);
        const auto stride = inner ? prop_element_stride(inner) : 0;
        if (v.num < 0 || v.num > 8192 || (v.num && (stride <= 0 || !v.data)))
            throw std::runtime_error("invalid checkpoint key array");
        w.word(uint32_t(v.num));
        for (int i = 0; w && i < v.num; ++i)
            key_element(w, inner, static_cast<const uint8_t*>(v.data) + size_t(i) * stride, depth + 1);
        break;
    }
    case PropKind::Struct: {
        const auto* type = prop_struct_type(p);
        if (!type) throw std::runtime_error("invalid checkpoint key struct");
        for (const auto* field : type->all_props)
            elements(field, a + field->offset,
                [&](const uint8_t* el) { key_element(w, field, el, depth + 1); });
        break;
    }
    default: throw std::runtime_error("unsupported checkpoint key property");
    }
}
struct KeyWrite {
    CheckpointWriter& into;
    explicit operator bool() const { return true; }
    void byte(uint8_t v) { into.byte(v); }
    void word(uint32_t v) { into.word(v); }
    void raw(const uint8_t* data, size_t n) {
        if (n > kCheckpointMaxBytes - into.bytes.size())
            throw std::runtime_error("checkpoint key too large");
        if (n) into.bytes.insert(into.bytes.end(), data, data + n);
    }
};
struct KeyMatch {
    const uint8_t*& cursor;
    const uint8_t* end;
    bool matches = true;
    explicit operator bool() const { return matches; }
    void byte(uint8_t v) { raw(&v, 1); }
    void word(uint32_t v) {
        const uint8_t bytes[] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
        raw(bytes, sizeof bytes);
    }
    void raw(const uint8_t* data, size_t n) {
        if (!matches || !n) return;
        matches = size_t(end - cursor) >= n && std::memcmp(cursor, data, n) == 0;
        if (matches) cursor += n;
    }
};
void validate_element(CheckpointReader& r, const Property* p, unsigned depth) {
    if (!p || depth > 24) throw std::runtime_error("invalid checkpoint property descriptor");
    switch (p->pk) {
    case PropKind::Bool:
        if (r.byte() > 1) throw std::runtime_error("invalid checkpoint boolean");
        break;
    case PropKind::Byte: (void)r.byte(); break;
    case PropKind::Int: case PropKind::Float: (void)r.word(); break;
    case PropKind::Name: (void)r.text(); (void)r.count(INT32_MAX); break;
    case PropKind::Str: case PropKind::Object: case PropKind::Component: case PropKind::Class:
        (void)r.text(); break;
    case PropKind::Struct: {
        const auto* type = prop_struct_type(p);
        if (!type) throw std::runtime_error("invalid checkpoint struct");
        for (const auto* field : type->all_props)
            for (int i = 0; i < field->array_dim; ++i) validate_element(r, field, depth + 1);
        break;
    }
    case PropKind::Array: {
        const auto* inner = prop_inner(p);
        const auto n = r.count(8192);
        if (!inner || prop_element_stride(inner) <= 0 ||
            uint64_t(n) * prop_element_stride(inner) > kCheckpointMaxBytes)
            throw std::runtime_error("invalid checkpoint array");
        for (unsigned i = 0; i < n; ++i) validate_element(r, inner, depth + 1);
        break;
    }
    default: throw std::runtime_error("unsupported checkpoint property kind");
    }
}
} // namespace

void checkpoint_property_key(CheckpointWriter& w, const Property* p, const uint8_t* addr) {
    KeyWrite write{w};
    elements(p, addr, [&](const uint8_t* el) { key_element(write, p, el, 0); });
}

bool checkpoint_property_matches_key(const Property* p, const uint8_t* addr,
                                     const uint8_t*& cursor, const uint8_t* end) {
    KeyMatch compare{cursor, end};
    elements(p, addr, [&](const uint8_t* el) { key_element(compare, p, el, 0); });
    return bool(compare);
}

void checkpoint_validate_property(CheckpointReader& r, const Property* p) {
    if (!p) throw std::runtime_error("missing checkpoint property");
    for (int i = 0; i < p->array_dim; ++i) validate_element(r, p, 0);
}

void checkpoint_validate_fields(CheckpointReader& r, const Class* type,
                                std::initializer_list<const char*> selected) {
    std::vector<std::string> seen;
    for (auto n = r.count(uint32_t(selected.size())); n; --n) {
        auto field = r.text();
        if (!type || std::find(selected.begin(), selected.end(), std::string_view(field)) == selected.end() ||
            std::find(seen.begin(), seen.end(), field) != seen.end())
            throw std::runtime_error("unexpected checkpoint field");
        auto bytes = r.blob();
        CheckpointReader row{bytes};
        checkpoint_validate_property(row, type->find_prop(names().make(field)));
        row.end();
        seen.push_back(std::move(field));
    }
}

void checkpoint_write_property(CheckpointWriter& w, const Property* p, const uint8_t* addr) {
    elements(p, addr, [&](const uint8_t* at) { write_element(w, p, at, 0); });
}
void checkpoint_read_property(CheckpointReader& r, const Property* p, uint8_t* addr,
                              const CheckpointResolve& resolve) {
    elements(p, addr, [&](uint8_t* at) { read_element(r, p, at, resolve, 0); });
}

void checkpoint_write_fields(CheckpointWriter& out, const Object* o,
                             std::initializer_list<const char*> selected,
                             const char* override_field, const uint8_t* override_value) {
    const auto count_at = out.bytes.size();
    out.word(0);
    uint32_t count = 0;
    if (o && o->props && o->cls)
        for (const char* name : selected) {
            const auto* p = o->cls->find_prop(names().make(name));
            if (!p) continue;
            const bool override = override_field && override_value &&
                                  std::strcmp(name, override_field) == 0;
            out.text(name);
            const auto length_at = out.bytes.size();
            out.word(0);
            checkpoint_write_property(out, p, override ? override_value : o->props + p->offset);
            out.patch(length_at, uint32_t(out.bytes.size() - length_at - 4));
            ++count;
        }
    out.patch(count_at, count);
}
void checkpoint_read_fields(CheckpointReader& r, Object* o,
                            std::initializer_list<const char*> selected,
                            const CheckpointResolve& resolve) {
    for (auto n = r.count(uint32_t(selected.size())); n; --n) {
        const auto field = r.text();
        const auto blob = r.blob();
        if (!o || !o->props || !o->cls ||
            std::find(selected.begin(), selected.end(), std::string_view(field)) == selected.end())
            continue;
        if (const auto* p = o->cls->find_prop(names().make(field))) {
            CheckpointReader props{blob};
            checkpoint_read_property(props, p, o->props + p->offset, resolve);
            note_store(o, p, o->props + p->offset);
            props.end();
        }
    }
}

} // namespace amr
