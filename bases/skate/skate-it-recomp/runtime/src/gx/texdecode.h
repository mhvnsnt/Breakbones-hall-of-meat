#pragma once
#include <cstdint>

// GX texture formats -> linear RGBA8 (R,G,B,A byte order).
namespace texdecode {

enum Format : uint32_t {
    I4 = 0, I8 = 1, IA4 = 2, IA8 = 3, RGB565 = 4, RGB5A3 = 5, RGBA8 = 6,
    C4 = 8, C8 = 9, C14X2 = 10, CMPR = 14,
};
enum TlutFormat : uint32_t { TLUT_IA8 = 0, TLUT_RGB565 = 1, TLUT_RGB5A3 = 2 };

// Size in bytes of one mip level (rounded up to whole tiles).
uint32_t level_size(uint32_t fmt, uint32_t w, uint32_t h);
bool is_palette(uint32_t fmt);

// Decodes w x h texels from tiled `src` into `dst` (w*h*4 bytes).
// `tlut` points to big-endian palette entries (for C4/C8/C14X2).
void decode(uint8_t* dst, const uint8_t* src, uint32_t fmt, uint32_t w, uint32_t h,
            const uint8_t* tlut, uint32_t tlut_fmt);

}  // namespace texdecode
