#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "core/package.h"
#include "core/particle_source.h"

namespace amr::me::params {

inline apt::Value parameter(Object* instance, const char* list, Name key) {
    auto values = apt::property(instance, list);
    for (int i = 0; i < values.array().num; ++i) {
        const auto row = values.element(i);
        if (row.field("ParameterName").as<Name>(PropKind::Name) == key)
            return row.field("ParameterValue");
    }
    return {};
}

// A cooked FStaticParameterSet can occur twice in a v536 instance, once
// for each shader platform. Bind by the expression GUID AND the local
// FName. Do not select a switch by its offset in one particular asset.
using Guid = std::array<uint32_t, 4>;

inline int static_entry(const std::vector<Name>& local, const std::vector<uint8_t>& data,
                        const Guid& guid, Name key, bool mask, bool overrides_only) {
    if (guid == Guid{}) return -1;
    const size_t words = mask ? 4 : 1, bytes = 12 + words * 4;
    int result = -1;
    for (size_t i = bytes; i + sizeof guid <= data.size(); ++i) {
        if (std::memcmp(data.data() + i, guid.data(), sizeof guid)) continue;
        Reader r(data.data() + i - bytes, bytes, false);
        const auto index = r.u32();
        const auto number = r.i32();
        if (index >= local.size() || Name{local[index].index, number} != key || !r.ok()) continue;
        int value = 0;
        for (size_t k = 0; k < words; ++k) {
            const uint32_t bit = r.u32();
            if (bit > 1) throw std::runtime_error("invalid static channel");
            value |= int(bit << k);
        }
        const auto overridden = r.u32();
        if (!overridden && overrides_only) continue;
        if (overridden > 1 || !r.ok() || (result >= 0 && value != result))
            throw std::runtime_error("inconsistent static parameter");
        result = value;
    }
    return result;
}

// A false child override is a value, distinct from a missing entry.
template<class Read>
inline int inherited(size_t count, Read read) {
    for (size_t i = 0; i < count; ++i) {
        const int value = read(i);
        if (value >= 0) return value;
    }
    return -1;
}

inline int static_value(const Object* instance, const std::vector<uint8_t>& data, Object* expression,
                        Name key, bool mask, bool overrides_only = false) {
    if (!instance || !instance->package || !expression || data.empty()) return -1;
    const auto guid = apt::property(expression, "ExpressionGUID").as<Guid>(PropKind::Struct);
    return static_entry(instance->package->name_map(), data, guid, key, mask, overrides_only);
}

}  // namespace amr::me::params
