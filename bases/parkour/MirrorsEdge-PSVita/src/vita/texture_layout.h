#pragma once

#include <cstddef>

namespace amr::vita {

constexpr size_t texture_chain_bytes(size_t bytes) {
    return (bytes + 15u) & ~size_t(15);
}

constexpr size_t texture_mip_stride(size_t bytes, bool swizzled) {
    // GXM packs swizzled levels together, including the last single-block BC1 mips.
    return swizzled ? bytes : texture_chain_bytes(bytes);
}

constexpr size_t cube_face_stride(size_t bytes, unsigned width, unsigned levels) {
    return width >= 32 && levels > 1 ? (bytes + 2047u) & ~size_t(2047) : bytes;
}

}  // namespace amr::vita
