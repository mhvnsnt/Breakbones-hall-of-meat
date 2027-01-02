#pragma once

#include <cstring>
#include <string>
#include <unordered_map>

#include "linker.h"
#include "props.h"

namespace amr::apt {

// A name lookup that never interns: a property or class name that is not in
// the table cannot exist, and interning it would shift the indices of names
// created later (the state hash reads raw name indices). Memoized per
// literal. A missed name can appear when another package is linked.
inline bool existing_name(const char* text, Name* out) {
    if (const uint32_t known = names().literal(text); known != UINT32_MAX) {
        *out = Name{known, 0};
        return true;
    }
    struct Memo { std::string text; uint32_t index; size_t table_size; };
    static std::unordered_map<const char*, Memo> memo;
    auto it = memo.find(text);
    if (it == memo.end() || it->second.text != text ||
        (it->second.index == UINT32_MAX && it->second.table_size != names().size()))
        it = memo.insert_or_assign(text, Memo{text, names().find(text), names().size()}).first;
    if (it->second.index == UINT32_MAX) return false;
    names().keep_literal(text, it->second.index);
    *out = Name{it->second.index, 0};
    return true;
}

inline const Property* find_property(const Struct* s, const char* name) {
    Name n;
    return s && existing_name(name, &n) ? s->find_prop(n) : nullptr;
}

inline bool is_a(const Object* object, const char* type) {
    Name name;
    if (!existing_name(type, &name)) return false;
    for (auto* cls = object ? object->cls : nullptr; cls; cls = cls->super_class())
        if (cls->name == name) return true;
    return false;
}

struct Value {
    const Property* property = nullptr;
    const uint8_t* data = nullptr;

    template<class T>
    T as(PropKind kind, T fallback = {}) const {
        if (!property || !data || property->pk != kind || property->elem_size < int(sizeof(T)))
            return fallback;
        T value;
        std::memcpy(&value, data, sizeof value);
        return value;
    }

    bool flag(bool fallback = false) const {
        return property && data && property->pk == PropKind::Bool
            ? bool_get(property, data) : fallback;
    }

    Object* object() const {
        if (!property || !data) return nullptr;
        switch (property->pk) {
        case PropKind::Object: case PropKind::Component: case PropKind::Class:
            return as<Object*>(property->pk);
        default: return nullptr;
        }
    }

    Value field(const char* name) const {
        const auto* structure = property ? prop_struct_type(property) : nullptr;
        const auto* p = find_property(structure, name);
        return {p, p && data ? data + p->offset : nullptr};
    }

    ScriptArray array() const { return as<ScriptArray>(PropKind::Array); }

    Value element(int32_t index) const {
        const auto* inner = property ? prop_inner(property) : nullptr;
        const ScriptArray a = array();
        if (!inner || !a.data || index < 0 || index >= a.num) return {};
        return {inner, static_cast<const uint8_t*>(a.data) + size_t(index) * prop_element_stride(inner)};
    }
};

inline Value property(const Object* object, const char* name) {
    const auto* p = object && object->cls ? find_property(object->cls, name) : nullptr;
    return {p, p && object->props ? object->props + p->offset : nullptr};
}

inline std::string type_name(const Object* object) {
    return object && object->cls ? names().str(object->cls->name) : std::string();
}

// The material that a part of a mesh particle wears: the one of the level when the type data asks for it, else the one that a
// ParticleModuleMeshMaterial names for this part, else the one of the mesh.
inline Object* mesh_material(const Object* level, const Object* type, int part, Object* own) {
    if (property(type,"bOverrideMaterial").flag())
        return property(property(level,"RequiredModule").object(),"Material").object();
    const Value modules = property(level,"Modules");
    for (int32_t i = 0; i < modules.array().num; ++i) {
        const Object* module = modules.element(i).object();
        if (!is_a(module,"ParticleModuleMeshMaterial") || !property(module,"bEnabled").flag(true)) continue;
        const Value list = property(module,"MeshMaterials");
        if (part < list.array().num)
            if (Object* named = list.element(part).object()) return named;
    }
    return own;
}

} // namespace amr::apt
