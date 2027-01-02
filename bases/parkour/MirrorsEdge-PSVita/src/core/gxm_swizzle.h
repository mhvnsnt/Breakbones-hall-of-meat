// GXM swizzled texture layout for the Vita.
//
// sceGxmTextureInitLinear rejects compressed (DXT) textures on console
// (SCE_GXM_ERROR_UNSUPPORTED); sceGxmTextureInitSwizzled accepts power-of-two
// sizes. Its memory order is Morton/Z-order over the texture elements, with the
// rows/columns of a square tile transposed when the two dimensions differ (the
// layout used by GXT files, see the FireyFly/GXTConvert unswizzler). For DXT
// the "elements" are 4x4 blocks, so width/height below are the block counts.
//
// This module has no psp2 dependency so the host unit tests exercise it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace amr {

// True for widths/heights accepted by sceGxmTextureInitSwizzled: non-zero
// powers of two.
bool gxm_pot_size(uint32_t value);

// Logical element (x, y) for swizzled memory element `i`. Returns false when
// the dimensions are not power-of-two or the indices are out of range.
bool gxm_swizzle_element(uint32_t i, uint32_t width, uint32_t height, uint32_t* x,
                         uint32_t* y);

// Rearranges one linear row-major mip (width*height elements of `element_bytes`)
// into GXM swizzled memory order. On error sets *error and returns false.
bool gxm_swizzle_mip(const uint8_t* src, size_t src_bytes, uint32_t width, uint32_t height,
                     uint32_t element_bytes, std::vector<uint8_t>* out, std::string* error);

// The same order for elements of four bytes, one band of rows at a time, so that a level can be rearranged while it is
// read. `row` starts a band of gxm_band_rows(width, height) rows. `dst` is the whole level and is only written, block after block.
uint32_t gxm_band_rows(uint32_t width, uint32_t height);
void gxm_swizzle_band(const uint32_t* band, uint32_t width, uint32_t height, uint32_t row, uint32_t* dst);

}  // namespace amr
