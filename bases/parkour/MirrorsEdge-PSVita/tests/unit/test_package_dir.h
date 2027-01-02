#pragma once

#include <cstdlib>

namespace amrtest {

// Keep the original local default for runs without an explicit package set.
inline const char* package_data_dir() {
    const char* dir = std::getenv("AMR_PACKAGE_DIR");
    return dir && *dir ? dir : "/Users/anezium/vita-j0/madness-spike/amr-data/packages";
}

}  // namespace amrtest
