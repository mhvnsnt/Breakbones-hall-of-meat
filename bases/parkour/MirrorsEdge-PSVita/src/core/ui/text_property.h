// A property by a text that was put together for one call. Its address says nothing the next time, so the memo of
// apt::existing_name, which keeps every address for good, is left out.
#pragma once

#include <string>

#include "core/particle_source.h"

namespace amr::ui {

inline apt::Value property_named(const Object* o, const std::string& name) {
    const uint32_t index = o && o->cls ? names().find(name) : UINT32_MAX;
    const auto* p = index == UINT32_MAX ? nullptr : o->cls->find_prop(Name{index, 0});
    return {p, p && o->props ? o->props + p->offset : nullptr};
}

}  // namespace amr::ui
