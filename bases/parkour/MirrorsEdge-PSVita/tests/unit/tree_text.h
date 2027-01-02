// The text of an object and of all that it owns: classes, names, templates,
// plain values, and references by number or by path. Equal texts are equal
// copies, whatever their addresses.
#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/objects.h"
#include "core/props.h"

namespace test_support {

struct TreeText {
    std::string out;
    std::map<const amr::Object*, size_t> numbers;
    std::vector<const amr::Object*> open;

    void reference(const amr::Object* o) {
        const amr::Object* root = open.front();
        bool own = false;
        for (const auto* p = o; p; p = p->outer) own |= p == root;
        if (!o) out += " null";
        else if (!own) out += " " + o->path();
        else {
            const auto [at, fresh] = numbers.try_emplace(o, numbers.size());
            if (fresh) open.push_back(o);
            out += " #" + std::to_string(at->second);
        }
    }
    void value(const amr::Property* p, const uint8_t* at) {
        using amr::PropKind;
        if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
            const amr::Object* o;
            std::memcpy(&o, at, sizeof o);
            return reference(o);
        }
        if (p->pk == PropKind::Struct) {
            if (auto* type = amr::prop_struct_type(p)) each(type, at);
            return;
        }
        if (p->pk == PropKind::Array) {
            const auto& array = *reinterpret_cast<const amr::ScriptArray*>(at);
            auto* inner = amr::prop_inner(p);
            out += " [" + std::to_string(array.num);
            for (int i = 0; inner && i < array.num; ++i)
                value(inner, static_cast<const uint8_t*>(array.data) + size_t(i) * size_t(amr::prop_element_stride(inner)));
            out += "]";
            return;
        }
        if (amr::prop_owns_memory(p)) return;  // strings: props_copy_plan has them
        for (int i = 0; i < amr::prop_element_stride(p); ++i) out += char('a' + (at[i] >> 4)), out += char('a' + (at[i] & 15));
    }
    void each(const amr::Struct* type, const uint8_t* base) {
        for (const auto* p : type->all_props)
            for (int i = 0; i < p->array_dim; ++i)
                value(p, base + p->offset + size_t(i) * size_t(amr::prop_element_stride(p)));
    }
};

inline std::string tree_text(const amr::Object* root) {
    TreeText t;
    t.open.push_back(root);
    t.numbers[root] = 0;
    for (size_t i = 0; i < t.open.size(); ++i) {
        const auto* o = t.open[i];
        t.out += "\n" + std::to_string(i) + " " + (o->cls ? amr::names().str(o->cls->name) : "-") + " " +
                 (i ? amr::names().str(o->name) : "") + " of " + (o->archetype ? o->archetype->path() : "-") + " in";
        if (i) t.reference(o->outer);
        if (o->cls && o->props) t.each(o->cls, o->props);
    }
    return t.out;
}

}  // namespace test_support
