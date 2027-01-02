#include <algorithm>
#include "vtxload.h"

#include <cstring>

#include "../memory.h"
#include "gx.h"

namespace vtxload {

namespace {

inline uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

uint32_t comp_size(uint32_t fmt) {
    switch (fmt) { case 0: case 1: return 1; case 2: case 3: return 2; default: return 4; }
}

uint32_t color_size(uint32_t fmt) {
    switch (fmt) { case 0: case 3: return 2; case 1: case 4: return 3; default: return 4; }
}

// Reads n components of one format into dst.
inline void read_comps(float* dst, const uint8_t* s, uint32_t n, uint32_t fmt, float scale) {
    switch (fmt) {
    case 0: for (uint32_t k = 0; k < n; k++) dst[k] = s[k] * scale; break;
    case 1: for (uint32_t k = 0; k < n; k++) dst[k] = (int8_t)s[k] * scale; break;
    case 2: for (uint32_t k = 0; k < n; k++) dst[k] = be16(s + k * 2) * scale; break;
    case 3: for (uint32_t k = 0; k < n; k++) dst[k] = (int16_t)be16(s + k * 2) * scale; break;
    default:
        for (uint32_t k = 0; k < n; k++) {
            uint32_t v = be32(s + k * 4);
            memcpy(&dst[k], &v, 4);
        }
        break;
    }
}

void read_color(const uint8_t* p, uint32_t fmt, uint8_t out[4]) {
    switch (fmt) {
    case 0: {  // RGB565
        uint16_t v = be16(p);
        out[0] = (uint8_t)((v >> 11) << 3 | (v >> 13));
        out[1] = (uint8_t)(((v >> 5) & 63) << 2 | ((v >> 9) & 3));
        out[2] = (uint8_t)((v & 31) << 3 | ((v >> 2) & 7));
        out[3] = 255;
        break;
    }
    case 1: case 2: out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = 255; break;
    case 3: {  // RGBA4444
        uint16_t v = be16(p);
        out[0] = (uint8_t)((v >> 12) * 17);
        out[1] = (uint8_t)(((v >> 8) & 15) * 17);
        out[2] = (uint8_t)(((v >> 4) & 15) * 17);
        out[3] = (uint8_t)((v & 15) * 17);
        break;
    }
    case 4: {  // RGBA6666
        uint32_t v = (uint32_t)p[0] << 16 | p[1] << 8 | p[2];
        auto e6 = [](uint32_t x) { return (uint8_t)(x << 2 | x >> 4); };
        out[0] = e6((v >> 18) & 63);
        out[1] = e6((v >> 12) & 63);
        out[2] = e6((v >> 6) & 63);
        out[3] = e6(v & 63);
        break;
    }
    default: out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = p[3]; break;
    }
}

// One attribute of the vertex stream, resolved once per draw.
enum Kind : uint8_t { K_MTX, K_POS, K_NRM, K_NRM3, K_COL, K_TEX };
struct Step {
    Kind kind;
    uint8_t mode;     // 1 direct, 2 idx8, 3 idx16
    uint8_t fmt;
    uint8_t n;        // components (or vectors for normals)
    uint8_t slot;     // matrix slot / color / texcoord index
    uint32_t size;    // bytes of the attribute data
    uint32_t base, stride;  // indexed array
    float scale;
};

const uint8_t kZero[64] = {};

// Attribute data: inline in the stream, or an element of an indexed array.
inline const uint8_t* source(const uint8_t*& p, const Step& s) {
    if (s.mode == 1) {
        const uint8_t* r = p;
        p += s.size;
        return r;
    }
    uint32_t idx;
    if (s.mode == 2) { idx = p[0]; p += 1; }
    else { idx = be16(p); p += 2; }
    uint32_t pa = s.base + idx * s.stride;
    if (!mem::valid_phys(pa, s.size)) return kZero;
    return mem::phys(pa);
}

int build_steps(Step* steps, const gx::VtxDesc& d, const gx::VtxFmt& f, const uint32_t* cp) {
    int ns = 0;
    auto indexed = [&](Step& s, int array) {
        if (s.mode >= 2) {
            s.base = cp[0xA0 + array];
            s.stride = cp[0xB0 + array];
        }
    };
    if (d.pnmtx) steps[ns++] = Step{K_MTX, 1, 0, 0, 0, 1, 0, 0, 0};
    for (int t = 0; t < 8; t++)
        if (d.texmtx[t]) steps[ns++] = Step{K_MTX, 1, 0, 0, (uint8_t)(1 + t), 1, 0, 0, 0};
    if (d.pos) {
        uint32_t n = f.pos_cnt ? 3 : 2;
        Step s{K_POS, d.pos, f.pos_fmt, (uint8_t)n, 0, n * comp_size(f.pos_fmt), 0, 0, 1.0f / (float)(1u << f.pos_shift)};
        indexed(s, 0);
        steps[ns++] = s;
    }
    if (d.nrm) {
        uint32_t cs = comp_size(f.nrm_fmt);
        float scale = (f.nrm_fmt == 1 || f.nrm_fmt == 0) ? 1.0f / 64 : 1.0f / 16384;
        if (f.nrm_cnt && f.nrm_idx3 && d.nrm != 1) {
            // Normal, binormal, tangent each with their own index; each index
            // addresses its own vector within the element.
            for (int k = 0; k < 3; k++) {
                Step s{K_NRM3, d.nrm, f.nrm_fmt, 3, (uint8_t)k, 3 * cs, 0, 0, scale};
                indexed(s, 1);
                steps[ns++] = s;
            }
        } else {
            uint32_t vecs = f.nrm_cnt ? 3 : 1;
            Step s{K_NRM, d.nrm, f.nrm_fmt, (uint8_t)vecs, 0, vecs * 3 * cs, 0, 0, scale};
            indexed(s, 1);
            steps[ns++] = s;
        }
    }
    for (int c = 0; c < 2; c++) {
        if (!d.col[c]) continue;
        Step s{K_COL, d.col[c], f.col_fmt[c], 0, (uint8_t)c, color_size(f.col_fmt[c]), 0, 0, 0};
        indexed(s, 2 + c);
        steps[ns++] = s;
    }
    for (int t = 0; t < 8; t++) {
        if (!d.tex[t]) continue;
        uint32_t n = f.tex_cnt[t] ? 2 : 1;
        Step s{K_TEX, d.tex[t], f.tex_fmt[t], (uint8_t)n, (uint8_t)t, n * comp_size(f.tex_fmt[t]), 0, 0,
               1.0f / (float)(1u << f.tex_shift[t])};
        indexed(s, 4 + t);
        steps[ns++] = s;
    }
    return ns;
}

}  // namespace

void load(const uint8_t* data, uint32_t count, int vat, HostVertex* out, Present& present) {
    gx::VtxDesc d = gx::vtx_desc();
    gx::VtxFmt f = gx::vtx_fmt(vat);
    const uint32_t* cp = gx::state.cp;
    uint32_t mia = cp[0x30], mib = cp[0x40];

    // Template vertex: default matrix indices, everything else zero.
    HostVertex tmpl;
    memset(&tmpl, 0, sizeof(tmpl));
    uint8_t def_mtx[9] = {
        (uint8_t)(mia & 63), (uint8_t)((mia >> 6) & 63), (uint8_t)((mia >> 12) & 63),
        (uint8_t)((mia >> 18) & 63), (uint8_t)((mia >> 24) & 63), (uint8_t)(mib & 63),
        (uint8_t)((mib >> 6) & 63), (uint8_t)((mib >> 12) & 63), (uint8_t)((mib >> 18) & 63),
    };
    memcpy(tmpl.mtx, def_mtx, 9);

    present.nrm = d.nrm != 0;
    present.nbt = d.nrm != 0 && f.nrm_cnt;
    for (int c = 0; c < 2; c++) present.col[c] = d.col[c] != 0;
    for (int t = 0; t < 8; t++) present.tex[t] = d.tex[t] != 0;

    Step steps[24];
    int ns = build_steps(steps, d, f, cp);

    const uint8_t* p = data;
    for (uint32_t v = 0; v < count; v++) {
        HostVertex& hv = out[v];
        memcpy(&hv, &tmpl, sizeof(hv));
        for (int i = 0; i < ns; i++) {
            const Step& s = steps[i];
            switch (s.kind) {
            case K_MTX: hv.mtx[s.slot] = *p++ & 63; break;
            case K_POS: read_comps(hv.pos, source(p, s), s.n, s.fmt, s.scale); break;
            case K_NRM: {
                const uint8_t* src = source(p, s);
                uint32_t cs = s.size / (s.n * 3u);
                read_comps(hv.nrm, src, 3, s.fmt, s.scale);
                if (s.n == 3) {
                    read_comps(hv.binrm, src + 3 * cs, 3, s.fmt, s.scale);
                    read_comps(hv.tangent, src + 6 * cs, 3, s.fmt, s.scale);
                }
                break;
            }
            case K_NRM3: {
                const uint8_t* src = source(p, s);
                uint32_t cs = s.size / 3u;
                float* dst = s.slot == 0 ? hv.nrm : s.slot == 1 ? hv.binrm : hv.tangent;
                read_comps(dst, src + s.slot * 3 * cs, 3, s.fmt, s.scale);
                break;
            }
            case K_COL: read_color(source(p, s), s.fmt, hv.col[s.slot]); break;
            case K_TEX: read_comps(hv.tex[s.slot], source(p, s), s.n, s.fmt, s.scale); break;
            }
        }
    }
}

uint64_t format_key(int vat) {
    const uint32_t* cp = gx::state.cp;
    gx::VtxDesc d = gx::vtx_desc();
    uint64_t h = 0x9E3779B97F4A7C15ull;
    auto add = [&](uint32_t v) { h = (h ^ v) * 0x100000001B3ull; h ^= h >> 29; };
    add(cp[0x50]); add(cp[0x60]); add(cp[0x30]); add(cp[0x40]);
    add(cp[0x70 + vat]); add(cp[0x80 + vat]); add(cp[0x90 + vat]);
    for (int i = 0; i < 12; i++) {
        uint8_t m = i == 0 ? d.pos : i == 1 ? d.nrm : i < 4 ? d.col[i - 2] : d.tex[i - 4];
        if (m >= 2) { add(cp[0xA0 + i]); add(cp[0xB0 + i]); }
    }
    return h;
}

int array_ranges(const uint8_t* data, uint32_t count, int vat, Range out[12]) {
    Step steps[24];
    int ns = build_steps(steps, gx::vtx_desc(), gx::vtx_fmt(vat), gx::state.cp), n = 0;
    uint32_t lo[24], hi[24];
    for (int i = 0; i < ns; i++) { lo[i] = ~0u; hi[i] = 0; }
    const uint8_t* p = data;
    for (uint32_t v = 0; v < count; v++)
        for (int i = 0; i < ns; i++) {
            if (steps[i].mode == 1) { p += steps[i].size; continue; }
            uint32_t idx = steps[i].mode == 2 ? p[0] : be16(p);
            p += steps[i].mode == 2 ? 1 : 2;
            lo[i] = std::min(lo[i], idx);
            hi[i] = std::max(hi[i], idx);
        }
    for (int i = 0; i < ns; i++) {
        if (steps[i].mode == 1) continue;
        uint32_t size = steps[i].kind == K_NRM3 ? steps[i].size * 3 : steps[i].size;
        Range r{steps[i].base + lo[i] * steps[i].stride, (hi[i] - lo[i]) * steps[i].stride + size};
        if (n == 12 || !mem::valid_phys(r.addr, r.len)) return -1;
        out[n++] = r;
    }
    return n;
}

}  // namespace vtxload
