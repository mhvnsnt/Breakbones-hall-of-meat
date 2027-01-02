#include "texdecode.h"

#include <cstring>

namespace texdecode {

namespace {

struct Tile {
    uint32_t w, h, bytes;
};

Tile tile_of(uint32_t fmt) {
    switch (fmt) {
    case I4: case C4: case CMPR: return {8, 8, 32};
    case I8: case IA4: case C8: return {8, 4, 32};
    case RGBA8: return {4, 4, 64};
    default: return {4, 4, 32};  // IA8, RGB565, RGB5A3, C14X2
    }
}

inline uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
inline uint8_t ex4(uint32_t v) { return (uint8_t)(v << 4 | v); }
inline uint8_t ex5(uint32_t v) { return (uint8_t)(v << 3 | v >> 2); }
inline uint8_t ex6(uint32_t v) { return (uint8_t)(v << 2 | v >> 4); }
inline uint8_t ex3(uint32_t v) { return (uint8_t)(v << 5 | v << 2 | v >> 1); }

inline void put(uint8_t* d, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    d[0] = r; d[1] = g; d[2] = b; d[3] = a;
}

inline void rgb565(uint8_t* d, uint16_t v) { put(d, ex5(v >> 11), ex6((v >> 5) & 63), ex5(v & 31), 255); }

inline void rgb5a3(uint8_t* d, uint16_t v) {
    if (v & 0x8000) put(d, ex5((v >> 10) & 31), ex5((v >> 5) & 31), ex5(v & 31), 255);
    else put(d, ex4((v >> 8) & 15), ex4((v >> 4) & 15), ex4(v & 15), ex3((v >> 12) & 7));
}

inline void ia8(uint8_t* d, uint16_t v) {
    uint8_t a = (uint8_t)(v >> 8), i = (uint8_t)v;
    put(d, i, i, i, a);
}

inline void palette(uint8_t* d, const uint8_t* tlut, uint32_t tfmt, uint32_t idx) {
    uint16_t v = tlut ? be16(tlut + idx * 2) : 0;
    switch (tfmt) {
    case TLUT_IA8: ia8(d, v); break;
    case TLUT_RGB565: rgb565(d, v); break;
    default: rgb5a3(d, v); break;
    }
}

// Decodes one tile's texel (x, y within the tile) from tile data `t`.
void cmpr_block(uint8_t out[16][4], const uint8_t* b) {
    uint16_t c0 = be16(b), c1 = be16(b + 2);
    uint8_t pal[4][4];
    rgb565(pal[0], c0);
    rgb565(pal[1], c1);
    if (c0 > c1) {
        for (int k = 0; k < 3; k++) {
            pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k]) / 3);
            pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k]) / 3);
        }
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int k = 0; k < 3; k++) pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2);
        pal[2][3] = 255;
        // Transparent black; color keeps the average like hardware does.
        for (int k = 0; k < 3; k++) pal[3][k] = pal[2][k];
        pal[3][3] = 0;
    }
    for (int y = 0; y < 4; y++) {
        uint8_t row = b[4 + y];
        for (int x = 0; x < 4; x++) {
            uint32_t sel = (row >> (6 - x * 2)) & 3;
            memcpy(out[y * 4 + x], pal[sel], 4);
        }
    }
}

}  // namespace

bool is_palette(uint32_t fmt) { return fmt == C4 || fmt == C8 || fmt == C14X2; }

uint32_t level_size(uint32_t fmt, uint32_t w, uint32_t h) {
    Tile t = tile_of(fmt);
    uint32_t tw = (w + t.w - 1) / t.w, th = (h + t.h - 1) / t.h;
    return tw * th * t.bytes;
}

void decode(uint8_t* dst, const uint8_t* src, uint32_t fmt, uint32_t w, uint32_t h,
            const uint8_t* tlut, uint32_t tlut_fmt) {
    Tile t = tile_of(fmt);
    uint32_t tiles_x = (w + t.w - 1) / t.w, tiles_y = (h + t.h - 1) / t.h;
    for (uint32_t ty = 0; ty < tiles_y; ty++) {
        for (uint32_t tx = 0; tx < tiles_x; tx++) {
            const uint8_t* tp = src + (ty * tiles_x + tx) * t.bytes;
            uint8_t px[64][4];
            switch (fmt) {
            case I4:
                for (int i = 0; i < 64; i++) {
                    uint8_t v = tp[i / 2];
                    uint8_t n = (i & 1) ? (v & 15) : (v >> 4);
                    uint8_t c = ex4(n);
                    put(px[i], c, c, c, c);
                }
                break;
            case I8:
                for (int i = 0; i < 32; i++) put(px[i], tp[i], tp[i], tp[i], tp[i]);
                break;
            case IA4:
                for (int i = 0; i < 32; i++) {
                    uint8_t a = ex4(tp[i] >> 4), c = ex4(tp[i] & 15);
                    put(px[i], c, c, c, a);
                }
                break;
            case IA8:
                for (int i = 0; i < 16; i++) ia8(px[i], be16(tp + i * 2));
                break;
            case RGB565:
                for (int i = 0; i < 16; i++) rgb565(px[i], be16(tp + i * 2));
                break;
            case RGB5A3:
                for (int i = 0; i < 16; i++) rgb5a3(px[i], be16(tp + i * 2));
                break;
            case RGBA8:
                // 32 bytes of AR pairs, then 32 bytes of GB pairs.
                for (int i = 0; i < 16; i++)
                    put(px[i], tp[i * 2 + 1], tp[32 + i * 2], tp[32 + i * 2 + 1], tp[i * 2]);
                break;
            case C4:
                for (int i = 0; i < 64; i++) {
                    uint8_t v = tp[i / 2];
                    palette(px[i], tlut, tlut_fmt, (i & 1) ? (v & 15) : (v >> 4));
                }
                break;
            case C8:
                for (int i = 0; i < 32; i++) palette(px[i], tlut, tlut_fmt, tp[i]);
                break;
            case C14X2:
                for (int i = 0; i < 16; i++) palette(px[i], tlut, tlut_fmt, be16(tp + i * 2) & 0x3FFF);
                break;
            case CMPR: {
                // 2x2 sub-blocks of 4x4 DXT1-style blocks.
                for (int sb = 0; sb < 4; sb++) {
                    uint8_t blk[16][4];
                    cmpr_block(blk, tp + sb * 8);
                    int ox = (sb & 1) * 4, oy = (sb >> 1) * 4;
                    for (int y = 0; y < 4; y++)
                        for (int x = 0; x < 4; x++) memcpy(px[(oy + y) * 8 + ox + x], blk[y * 4 + x], 4);
                }
                break;
            }
            default:
                for (uint32_t i = 0; i < t.w * t.h; i++) put(px[i], 255, 0, 255, 255);
                break;
            }
            for (uint32_t y = 0; y < t.h; y++) {
                uint32_t gy = ty * t.h + y;
                if (gy >= h) break;
                for (uint32_t x = 0; x < t.w; x++) {
                    uint32_t gx = tx * t.w + x;
                    if (gx >= w) break;
                    memcpy(dst + (gy * w + gx) * 4, px[y * t.w + x], 4);
                }
            }
        }
    }
}

}  // namespace texdecode
