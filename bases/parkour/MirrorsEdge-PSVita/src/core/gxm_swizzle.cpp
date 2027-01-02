#include "core/gxm_swizzle.h"

#include <cstring>

namespace amr {
namespace {

// Extracts the even bits: 0b...b1b0 -> 0b...b1b0.
uint32_t compact1by1(uint32_t value) {
    value &= 0x55555555u;
    value = (value ^ (value >> 1)) & 0x33333333u;
    value = (value ^ (value >> 2)) & 0x0F0F0F0Fu;
    value = (value ^ (value >> 4)) & 0x00FF00FFu;
    value = (value ^ (value >> 8)) & 0x0000FFFFu;
    return value;
}

}  // namespace

bool gxm_pot_size(uint32_t value) { return value != 0 && (value & (value - 1)) == 0; }

bool gxm_swizzle_element(uint32_t i, uint32_t width, uint32_t height, uint32_t* x,
                         uint32_t* y) {
    if (!x || !y || !gxm_pot_size(width) || !gxm_pot_size(height)) return false;
    const uint64_t area = uint64_t(width) * uint64_t(height);
    if (uint64_t(i) >= area) return false;
    const uint32_t min_dim = width < height ? width : height;
    unsigned k = 0;
    while ((1u << k) < min_dim) ++k;
    const uint32_t mask = min_dim - 1;
    uint32_t lx = compact1by1(i >> 1) & mask;
    uint32_t ly = compact1by1(i) & mask;
    const uint32_t upper = (i >> (2 * k)) << k;
    if (width >= height)
        lx |= upper;
    else
        ly |= upper;
    *x = lx;
    *y = ly;
    return lx < width && ly < height;
}

bool gxm_swizzle_mip(const uint8_t* src, size_t src_bytes, uint32_t width, uint32_t height,
                     uint32_t element_bytes, std::vector<uint8_t>* out, std::string* error) {
    auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    if (!src || !out) return fail("null buffer");
    if (!gxm_pot_size(width) || !gxm_pot_size(height)) return fail("dimensions are not powers of two");
    if (element_bytes == 0) return fail("zero element size");
    const uint64_t elements = uint64_t(width) * uint64_t(height);
    if (elements > uint64_t(SIZE_MAX) / element_bytes) return fail("mip is too large");
    if (src_bytes != size_t(elements) * element_bytes) return fail("mip size mismatch");
    out->resize(src_bytes);
    for (uint32_t i = 0; i < uint32_t(elements); ++i) {
        uint32_t x = 0, y = 0;
        if (!gxm_swizzle_element(i, width, height, &x, &y)) return fail("bad element");
        std::memcpy(out->data() + size_t(i) * element_bytes,
                    src + (size_t(y) * width + x) * element_bytes, element_bytes);
    }
    return true;
}

uint32_t gxm_band_rows(uint32_t width, uint32_t height) {
    const uint32_t side = width < height ? width : height;
    return side < 32 ? side : 32;
}

void gxm_swizzle_band(const uint32_t* band, uint32_t width, uint32_t height, uint32_t row, uint32_t* dst) {
    const uint32_t side = gxm_band_rows(width, height), area = side * side;
    uint16_t from[32 * 32];
    for (uint32_t i = 0; i < area; ++i) from[i] = uint16_t(compact1by1(i) * width + compact1by1(i >> 1));
    // Blocks of a band do not follow each other in memory, the elements of one block do.
    const uint32_t across = width / side, down = height / side, least = across < down ? across : down;
    auto spread = [](uint32_t v) {
        v = (v | (v << 8)) & 0x00FF00FFu;
        v = (v | (v << 4)) & 0x0F0F0F0Fu;
        v = (v | (v << 2)) & 0x33333333u;
        return (v | (v << 1)) & 0x55555555u;
    };
    const uint32_t by = row / side;
    for (uint32_t bx = 0; bx < across; ++bx) {
        const uint32_t square = (bx / least + by / least) * least * least;
        const uint32_t block = square + ((spread(bx & (least - 1)) << 1) | spread(by & (least - 1)));
        const uint32_t* src = band + size_t(bx) * side;
        uint32_t* out = dst + size_t(block) * area;
        for (uint32_t i = 0; i < area; ++i) out[i] = src[from[i]];
    }
}

}  // namespace amr
