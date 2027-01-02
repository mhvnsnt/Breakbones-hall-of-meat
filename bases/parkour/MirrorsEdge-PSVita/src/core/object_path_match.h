#pragma once
#include "objects.h"
#include <string_view>

namespace amr {
// Compare the same spelling as Object::path without materialising a string
// for every outer. Keep its exact fallback for empty names and long chains.
inline bool object_path_equals(const Object* object, std::string_view path) {
    const auto original = path;
    unsigned depth = 0;
    for (auto* part = object; part; part = part->outer) {
        const auto name = part->name;
        if (++depth > 64 || name.index >= names().size())
            return object->path() == original;
        const auto numbered = name.number ? names().str(name) : std::string{};
        const auto text = name.number ? std::string_view(numbered) : names().view(name.index);
        if (text.empty()) return object->path() == original;
        if (path.size() < text.size() || path.substr(path.size() - text.size()) != text) return false;
        path.remove_suffix(text.size());
        if (part->outer && depth < 64) {
            if (path.empty() || path.back() != '.') return false;
            path.remove_suffix(1);
        }
    }
    return path.empty();
}
} // namespace amr
