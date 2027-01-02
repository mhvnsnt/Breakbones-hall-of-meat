#pragma once
#include "core/package.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace amr::strip {
using Bytes = std::vector<uint8_t>;
inline void require(bool test, const std::string& message) {
    if (!test) throw std::runtime_error(message);
}
template<class T> T get(const Bytes& b, size_t at) {
    require(at <= b.size() && sizeof(T) <= b.size() - at, "truncated record");
    T t;
    std::memcpy(&t, b.data() + at, sizeof t);
    return t;
}
template<class T> void put(Bytes& b, size_t at, T t) {
    require(at <= b.size() && sizeof(T) <= b.size() - at, "invalid patch");
    std::memcpy(b.data() + at, &t, sizeof t);
}

// Use the same stream scan as AMB1. An unknown or malformed tag list
// conservatively keeps the complete body, including every field class.
inline Bytes compact(const Package& pkg, bool keep_mesh) {
    const auto& s = pkg.summary();
    require(s.is_me() && !s.compression_flags && s.depends_offset > 0 &&
            uint64_t(s.depends_offset) <= pkg.file_size(), "expected expanded v536/43");
    Bytes out(s.depends_offset), prefix;
    require(pkg.read_range(0, out.data(), out.size()), "short header");
    size_t entry = s.export_offset;
    for (size_t i = 0; i < pkg.exports().size(); ++i) {
        const auto& ex = pkg.exports()[i];
        const auto type = pkg.class_name_of_export(i);
        size_t count = ex.serial_size;
        if (type != "Level" && type != "Model" && type != "Polys" &&
            type != "AnimSequence" && type != "SkeletalMesh" &&
            type != "FaceFXAsset" && type != "FaceFXAnimSet" &&
            !(keep_mesh && type == "StaticMesh")) {
            bool whole;
            require(pkg.cooked_body(i, &prefix, &whole), "cannot scan " + type);
            if (!whole) count = std::min(count, prefix.size() + (type == "StaticMesh" ? 24 : 0));
        }
        // v536 has variable component and generation maps. Confirm the
        // location against the parser before touching either serial word.
        require(get<int32_t>(out, entry+32) == ex.serial_size &&
                get<int32_t>(out, entry+36) == ex.serial_offset &&
                out.size() + count <= INT32_MAX, "invalid export layout");
        put(out, entry+32, int32_t(count));
        put(out, entry+36, int32_t(out.size()));
        entry += 44 + 12ull * get<uint32_t>(out, entry+40);
        entry += 28 + 4ull * get<uint32_t>(out, entry+4);
        const auto start = out.size();
        out.resize(start + count);
        require(!count || pkg.read_range(ex.serial_offset, out.data()+start, count), "short body");
    }
    require(entry == size_t(s.depends_offset), "export map length");
    return out;
}
} // namespace amr::strip
