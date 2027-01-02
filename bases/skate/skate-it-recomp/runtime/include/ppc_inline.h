// Inline helpers used by recompiled code.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

#include "ppc_context.h"

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define PPC_LIKELY(x) (x)
#define PPC_UNLIKELY(x) (x)
#define PPC_INLINE __forceinline
static PPC_INLINE uint16_t bswap16(uint16_t v) { return _byteswap_ushort(v); }
static PPC_INLINE uint32_t bswap32(uint32_t v) { return _byteswap_ulong(v); }
static PPC_INLINE uint64_t bswap64(uint64_t v) { return _byteswap_uint64(v); }
#else
#define PPC_LIKELY(x) __builtin_expect(!!(x), 1)
#define PPC_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define PPC_INLINE inline __attribute__((always_inline))
static PPC_INLINE uint16_t bswap16(uint16_t v) { return __builtin_bswap16(v); }
static PPC_INLINE uint32_t bswap32(uint32_t v) { return __builtin_bswap32(v); }
static PPC_INLINE uint64_t bswap64(uint64_t v) { return __builtin_bswap64(v); }
#endif

// Guest virtual address -> host offset. Uncached mirrors (0xC/0xD) fold onto
// the cached ones (0x8/0x9) and the locked cache (0xE) lands at 0xA.
#define GUEST_OFS(ea) ((uint32_t)(ea) & 0xBFFFFFFFu)
// 0xCC000000-0xCDFFFFFF: Flipper/Hollywood hardware registers.
#define IS_MMIO(ea) (((uint32_t)(ea) >> 26) == 0x33u)

static PPC_INLINE uint32_t rotl32(uint32_t v, uint32_t s) { return s ? (v << s) | (v >> (32 - s)) : v; }
static PPC_INLINE float u2f(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static PPC_INLINE uint32_t f2u(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static PPC_INLINE double rnd_s(double v) { return (double)(float)v; }

// ---- unchecked guest memory access ----
static PPC_INLINE uint8_t mem_r8u(uint8_t* base, uint32_t ea) { return base[GUEST_OFS(ea)]; }
static PPC_INLINE uint16_t mem_r16u(uint8_t* base, uint32_t ea) { uint16_t v; memcpy(&v, base + GUEST_OFS(ea), 2); return bswap16(v); }
static PPC_INLINE uint32_t mem_r32u(uint8_t* base, uint32_t ea) { uint32_t v; memcpy(&v, base + GUEST_OFS(ea), 4); return bswap32(v); }
static PPC_INLINE uint64_t mem_r64u(uint8_t* base, uint32_t ea) { uint64_t v; memcpy(&v, base + GUEST_OFS(ea), 8); return bswap64(v); }
static PPC_INLINE void mem_w8u(uint8_t* base, uint32_t ea, uint32_t v) { base[GUEST_OFS(ea)] = (uint8_t)v; }
static PPC_INLINE void mem_w16u(uint8_t* base, uint32_t ea, uint32_t v) { uint16_t t = bswap16((uint16_t)v); memcpy(base + GUEST_OFS(ea), &t, 2); }
static PPC_INLINE void mem_w32u(uint8_t* base, uint32_t ea, uint32_t v) { uint32_t t = bswap32(v); memcpy(base + GUEST_OFS(ea), &t, 4); }
static PPC_INLINE void mem_w64u(uint8_t* base, uint32_t ea, uint64_t v) { uint64_t t = bswap64(v); memcpy(base + GUEST_OFS(ea), &t, 8); }

// ---- checked access (may hit MMIO) ----
static PPC_INLINE uint8_t mem_r8(uint8_t* base, uint32_t ea) { if (PPC_UNLIKELY(IS_MMIO(ea))) return mmio_r8(ea); return mem_r8u(base, ea); }
static PPC_INLINE uint16_t mem_r16(uint8_t* base, uint32_t ea) { if (PPC_UNLIKELY(IS_MMIO(ea))) return mmio_r16(ea); return mem_r16u(base, ea); }
static PPC_INLINE uint32_t mem_r32(uint8_t* base, uint32_t ea) { if (PPC_UNLIKELY(IS_MMIO(ea))) return mmio_r32(ea); return mem_r32u(base, ea); }
static PPC_INLINE uint64_t mem_r64(uint8_t* base, uint32_t ea) { if (PPC_UNLIKELY(IS_MMIO(ea))) return mmio_r64(ea); return mem_r64u(base, ea); }
static PPC_INLINE void mem_w8(uint8_t* base, uint32_t ea, uint32_t v) { if (PPC_UNLIKELY(IS_MMIO(ea))) { mmio_w8(ea, v); return; } mem_w8u(base, ea, v); }
static PPC_INLINE void mem_w16(uint8_t* base, uint32_t ea, uint32_t v) { if (PPC_UNLIKELY(IS_MMIO(ea))) { mmio_w16(ea, v); return; } mem_w16u(base, ea, v); }
static PPC_INLINE void mem_w32(uint8_t* base, uint32_t ea, uint32_t v) { if (PPC_UNLIKELY(IS_MMIO(ea))) { mmio_w32(ea, v); return; } mem_w32u(base, ea, v); }
static PPC_INLINE void mem_w64(uint8_t* base, uint32_t ea, uint64_t v) { if (PPC_UNLIKELY(IS_MMIO(ea))) { mmio_w64(ea, v); return; } mem_w64u(base, ea, v); }

#define CHECK_IRQ() do { if (PPC_UNLIKELY(g_irq_pending)) rt_check_irq(ctx, base); } while (0)

// ---- condition register ----
static PPC_INLINE void cmp_s(PPCContext& ctx, int fld, int32_t a, int32_t b) {
    uint8_t* c = &ctx.cr[fld * 4];
    c[0] = a < b; c[1] = a > b; c[2] = a == b; c[3] = (uint8_t)ctx.xer_so;
}
static PPC_INLINE void cmp_u(PPCContext& ctx, int fld, uint32_t a, uint32_t b) {
    uint8_t* c = &ctx.cr[fld * 4];
    c[0] = a < b; c[1] = a > b; c[2] = a == b; c[3] = (uint8_t)ctx.xer_so;
}
static PPC_INLINE void cmp_f(PPCContext& ctx, int fld, double a, double b) {
    uint8_t* c = &ctx.cr[fld * 4];
    if (a != a || b != b) { c[0] = 0; c[1] = 0; c[2] = 0; c[3] = 1; return; }
    c[0] = a < b; c[1] = a > b; c[2] = a == b; c[3] = 0;
}
static PPC_INLINE void set_cr0(PPCContext& ctx, uint32_t v) { cmp_s(ctx, 0, (int32_t)v, 0); }
static PPC_INLINE void set_cr0_eq(PPCContext& ctx) { ctx.cr[0] = 0; ctx.cr[1] = 0; ctx.cr[2] = 1; ctx.cr[3] = (uint8_t)ctx.xer_so; }
static PPC_INLINE void ppc_set_cr1(PPCContext& ctx) {
    ctx.cr[4] = (ctx.fpscr >> 31) & 1; ctx.cr[5] = (ctx.fpscr >> 30) & 1;
    ctx.cr[6] = (ctx.fpscr >> 29) & 1; ctx.cr[7] = (ctx.fpscr >> 28) & 1;
}
static PPC_INLINE uint32_t ppc_mfcr(PPCContext& ctx) {
    uint32_t v = 0;
    for (int i = 0; i < 32; i++) v |= (uint32_t)(ctx.cr[i] & 1) << (31 - i);
    return v;
}
static PPC_INLINE void ppc_mtcrf(PPCContext& ctx, uint32_t crm, uint32_t v) {
    for (int fld = 0; fld < 8; fld++)
        if (crm & (0x80u >> fld))
            for (int b = 0; b < 4; b++) ctx.cr[fld * 4 + b] = (v >> (31 - (fld * 4 + b))) & 1;
}
static PPC_INLINE uint32_t ppc_get_xer(PPCContext& ctx) {
    return (ctx.xer_so << 31) | (ctx.xer_ov << 30) | (ctx.xer_ca << 29) | (ctx.xer_bc & 0x7F);
}
static PPC_INLINE void ppc_set_xer(PPCContext& ctx, uint32_t v) {
    ctx.xer_so = (v >> 31) & 1; ctx.xer_ov = (v >> 30) & 1; ctx.xer_ca = (v >> 29) & 1; ctx.xer_bc = v & 0x7F;
}
static PPC_INLINE void ppc_mtfsf(PPCContext& ctx, uint32_t fm, uint32_t v) {
    uint32_t m = 0;
    for (int i = 0; i < 8; i++) if (fm & (0x80u >> i)) m |= 0xF0000000u >> (i * 4);
    ctx.fpscr = (ctx.fpscr & ~m) | (v & m);
}
static PPC_INLINE void ppc_mcrfs(PPCContext& ctx, int crfd, int crfs) {
    uint32_t n = (ctx.fpscr >> (28 - crfs * 4)) & 0xF;
    for (int b = 0; b < 4; b++) ctx.cr[crfd * 4 + b] = (n >> (3 - b)) & 1;
}

// ---- integer helpers ----
static PPC_INLINE uint32_t ppc_cntlzw(uint32_t v) {
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long i; return _BitScanReverse(&i, v) ? 31 - i : 32;
#else
    return v ? (uint32_t)__builtin_clz(v) : 32u;
#endif
}
static PPC_INLINE uint32_t ppc_divw(uint32_t a, uint32_t b) {
    int32_t sa = (int32_t)a, sb = (int32_t)b;
    if (sb == 0 || (a == 0x80000000u && sb == -1)) return sa < 0 ? 0xFFFFFFFFu : 0u;
    return (uint32_t)(sa / sb);
}
static PPC_INLINE uint32_t ppc_divwu(uint32_t a, uint32_t b) { return b ? a / b : 0u; }
static PPC_INLINE void ppc_sraw(PPCContext& ctx, int ra, uint32_t rs, uint32_t rb) {
    int32_t s = (int32_t)rs;
    uint32_t n = rb & 0x3F;
    if (n >= 32) { ctx.r[ra] = (uint32_t)(s >> 31); ctx.xer_ca = s < 0; return; }
    ctx.xer_ca = (s < 0) && n && ((uint32_t)s & ((1u << n) - 1));
    ctx.r[ra] = (uint32_t)(s >> n);
}
static PPC_INLINE bool ppc_trap_cond(uint32_t to, uint32_t a, uint32_t b) {
    int32_t sa = (int32_t)a, sb = (int32_t)b;
    return ((to & 16) && sa < sb) || ((to & 8) && sa > sb) || ((to & 4) && a == b) ||
           ((to & 2) && a < b) || ((to & 1) && a > b);
}
static PPC_INLINE void ppc_dcbz(uint8_t* base, uint32_t ea) { memset(base + GUEST_OFS(ea & ~31u), 0, 32); }
static PPC_INLINE void ppc_lswi(PPCContext& ctx, uint8_t* base, uint32_t ea, int rd, int nb) {
    int r = rd - 1, i = 0;
    while (nb > 0) {
        if (i == 0) { r = (r + 1) & 31; ctx.r[r] = 0; }
        ctx.r[r] |= (uint32_t)mem_r8(base, ea) << (24 - i);
        i += 8; if (i == 32) i = 0;
        ea++; nb--;
    }
}
static PPC_INLINE void ppc_stswi(PPCContext& ctx, uint8_t* base, uint32_t ea, int rs, int nb) {
    int r = rs - 1, i = 0;
    while (nb > 0) {
        if (i == 0) r = (r + 1) & 31;
        mem_w8(base, ea, (ctx.r[r] >> (24 - i)) & 0xFF);
        i += 8; if (i == 32) i = 0;
        ea++; nb--;
    }
}

// ---- float -> int ----
static PPC_INLINE int32_t ppc_fctiwz(double v) {
    if (v != v) return (int32_t)0x80000000;
    if (v >= 2147483647.0) return 0x7FFFFFFF;
    if (v <= -2147483648.0) return (int32_t)0x80000000;
    return (int32_t)v;
}
static PPC_INLINE int32_t ppc_fctiw(double v) {
    if (v != v) return (int32_t)0x80000000;
    double r = std::nearbyint(v);
    if (r >= 2147483647.0) return 0x7FFFFFFF;
    if (r <= -2147483648.0) return (int32_t)0x80000000;
    return (int32_t)r;
}

// ---- paired-single quantized load/store ----
static PPC_INLINE double psq_dequant(uint8_t* base, uint32_t ea, uint32_t type, uint32_t scale, uint32_t* size) {
    static const float kScale[64] = {
        1.0f / (1u << 0), 1.0f / (1u << 1), 1.0f / (1u << 2), 1.0f / (1u << 3), 1.0f / (1u << 4), 1.0f / (1u << 5), 1.0f / (1u << 6), 1.0f / (1u << 7),
        1.0f / (1u << 8), 1.0f / (1u << 9), 1.0f / (1u << 10), 1.0f / (1u << 11), 1.0f / (1u << 12), 1.0f / (1u << 13), 1.0f / (1u << 14), 1.0f / (1u << 15),
        1.0f / (1u << 16), 1.0f / (1u << 17), 1.0f / (1u << 18), 1.0f / (1u << 19), 1.0f / (1u << 20), 1.0f / (1u << 21), 1.0f / (1u << 22), 1.0f / (1u << 23),
        1.0f / (1u << 24), 1.0f / (1u << 25), 1.0f / (1u << 26), 1.0f / (1u << 27), 1.0f / (1u << 28), 1.0f / (1u << 29), 1.0f / (1u << 30), 1.0f / (1u << 31),
        (float)(1ull << 32), (float)(1ull << 31), (float)(1ull << 30), (float)(1ull << 29), (float)(1ull << 28), (float)(1ull << 27), (float)(1ull << 26), (float)(1ull << 25),
        (float)(1ull << 24), (float)(1ull << 23), (float)(1ull << 22), (float)(1ull << 21), (float)(1ull << 20), (float)(1ull << 19), (float)(1ull << 18), (float)(1ull << 17),
        (float)(1ull << 16), (float)(1ull << 15), (float)(1ull << 14), (float)(1ull << 13), (float)(1ull << 12), (float)(1ull << 11), (float)(1ull << 10), (float)(1ull << 9),
        (float)(1ull << 8), (float)(1ull << 7), (float)(1ull << 6), (float)(1ull << 5), (float)(1ull << 4), (float)(1ull << 3), (float)(1ull << 2), (float)(1ull << 1),
    };
    switch (type) {
    case 4: *size = 1; return (double)((float)mem_r8(base, ea) * kScale[scale]);
    case 5: *size = 2; return (double)((float)mem_r16(base, ea) * kScale[scale]);
    case 6: *size = 1; return (double)((float)(int8_t)mem_r8(base, ea) * kScale[scale]);
    case 7: *size = 2; return (double)((float)(int16_t)mem_r16(base, ea) * kScale[scale]);
    default: *size = 4; return (double)u2f(mem_r32(base, ea));
    }
}
static PPC_INLINE void psq_quant(uint8_t* base, uint32_t ea, uint32_t type, uint32_t scale, double v, uint32_t* size) {
    // ST_SCALE multiplies by 2^scale (signed 6-bit).
    int s = (int)(scale & 0x3F); if (s & 0x20) s -= 64;
    float f = (float)v;
    if (type >= 4) f = std::ldexp(f, s);
    switch (type) {
    case 4: { *size = 1; float c = f < 0 ? 0 : (f > 255 ? 255 : f); mem_w8(base, ea, (uint8_t)c); return; }
    case 5: { *size = 2; float c = f < 0 ? 0 : (f > 65535 ? 65535 : f); mem_w16(base, ea, (uint16_t)c); return; }
    case 6: { *size = 1; float c = f < -128 ? -128 : (f > 127 ? 127 : f); mem_w8(base, ea, (uint8_t)(int8_t)c); return; }
    case 7: { *size = 2; float c = f < -32768 ? -32768 : (f > 32767 ? 32767 : f); mem_w16(base, ea, (uint16_t)(int16_t)c); return; }
    default: *size = 4; mem_w32(base, ea, f2u(f)); return;
    }
}
static PPC_INLINE void psq_load(PPCContext& ctx, uint8_t* base, uint32_t ea, int w, int i, int fd) {
    uint32_t g = ctx.gqr[i];
    uint32_t type = (g >> 16) & 7, scale = (g >> 24) & 0x3F, sz;
    double a = psq_dequant(base, ea, type, scale, &sz);
    ctx.f[fd].ps0 = a;
    ctx.f[fd].ps1 = w ? 1.0 : psq_dequant(base, ea + sz, type, scale, &sz);
}
static PPC_INLINE void psq_store(PPCContext& ctx, uint8_t* base, uint32_t ea, int w, int i, int fs) {
    uint32_t g = ctx.gqr[i];
    uint32_t type = g & 7, scale = (g >> 8) & 0x3F, sz;
    psq_quant(base, ea, type, scale, ctx.f[fs].ps0, &sz);
    if (!w) psq_quant(base, ea + sz, type, scale, ctx.f[fs].ps1, &sz);
}
