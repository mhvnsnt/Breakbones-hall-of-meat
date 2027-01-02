#pragma once

#include <charconv>
#include "names.h"

namespace amr {

// NameTable::str spelling, appended without creating a string for each
// numbered actor. Private readers can own a block instead of a text vector.
inline void append_path_name(std::string& path, const NameTable& table, Name name) {
    if (name.index >= table.size()) {
        path += "<bad-name>";
        return;
    }
    path.append(table.view(name.index));
    if (!name.number) return;
    // The highest valid suffix is stored as the sign bit alone.
    const int32_t suffix = name.number == INT32_MIN ? INT32_MAX : name.number - 1;
    char digits[12];
    digits[0] = '_';
    auto end = std::to_chars(digits + 1, digits + sizeof digits, suffix).ptr;
    path.append(digits, size_t(end - digits));
}

}  // namespace amr
