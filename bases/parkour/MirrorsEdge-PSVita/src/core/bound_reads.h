#pragma once

#include "particle_source.h"
#include "world.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace amr::bound {

#ifndef __vita__
inline bool checking() {
    static const bool enabled = std::getenv("ME_CHECK_NAMES") != nullptr;
    return enabled;
}

inline void compare(const char* name, bool equal) {
    struct Audit {
        unsigned long long reads = 0, differences = 0;
        ~Audit() {
            std::fprintf(stderr, "ME_CHECK_NAMES reads=%llu differences=%llu\n", reads, differences);
        }
    };
    static Audit audit;
    ++audit.reads;
    if (!equal) {
        ++audit.differences;
        throw std::logic_error(std::string("different bound field: ") + name);
    }
}
#endif

// Only bind layouts. Each read observes the current property buffer, including
// writes made by a nested native. Preserve the named access for absent fields
// so optional names enter the name table in the original order.
template<class T, PropKind Kind, T (World::*Get)(Object*, const char*)>
struct Read {
    const Property* prop;
    const char* name;

    Read(Class* cls, const char* key) : prop(apt::find_property(cls, key)), name(key) {}

    T operator()(World& w, Object* o) const {
        if (!prop) return (w.*Get)(o, name);
        T value{};
        if (o && o->props && (prop->pk == Kind ||
            (Kind == PropKind::Object && prop->pk == PropKind::Component))) {
            const auto* address = o->props + prop->offset;
            if constexpr (Kind == PropKind::Bool) value = bool_get(prop, address);
            else std::memcpy(&value, address, sizeof value);
        }
#ifndef __vita__
        if (checking()) {
            const T expected = (w.*Get)(o, name);
            compare(name, !std::memcmp(&value, &expected, sizeof value));
        }
#endif
        return value;
    }
};

using Flag = Read<bool, PropKind::Bool, &World::get_bool>;
using Byte = Read<uint8_t, PropKind::Byte, &World::get_byte>;
using Scalar = Read<float, PropKind::Float, &World::get_float>;
using Vector = Read<Vec3, PropKind::Struct, &World::get_vec>;
using Rotation = Read<Rot3, PropKind::Struct, &World::get_rot>;
using Link = Read<Object*, PropKind::Object, &World::get_object>;

// Capture a row at native entry. A nested call on another class or linker
// can replace the cache without invalidating the caller's row.
template<class Layout>
std::shared_ptr<const Layout> bind(World& w, Object* object, bool slow) {
    struct Cache {
        const Linker* linker = nullptr;
        uint64_t generation = 0, revision = 0;
        std::unordered_map<Class*, std::shared_ptr<const Layout>> rows;
    };
    static Cache cache;
    auto& lk = w.linker();
    const auto generation = linker_generation();
    if (cache.linker != &lk || cache.generation != generation || cache.revision != lk.binding_revision()) {
        cache.rows.clear();
        cache.linker = &lk;
        cache.generation = generation;
        cache.revision = lk.binding_revision();
    }
    Class* type = slow || !object ? nullptr : object->cls;
    auto& row = cache.rows[type];
    if (!row) row = std::make_shared<Layout>(type);
    return row;
}

}  // namespace amr::bound
