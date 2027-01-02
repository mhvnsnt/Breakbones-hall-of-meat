#include "shadergen.h"

#include <algorithm>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>

namespace shadergen {

namespace {

struct Out {
    std::string s;
    void operator()(const char* f, ...) __attribute__((format(printf, 2, 3))) {
        char buf[1024];
        va_list ap;
        va_start(ap, f);
        vsnprintf(buf, sizeof(buf), f, ap);
        va_end(ap);
        s += buf;
    }
};

const char* kUniformBlock = R"(
layout(std140) uniform GX {
    vec4 xf_mtx[64];
    vec4 xf_nrm[32];
    vec4 xf_post[64];
    vec4 light_col[8];
    vec4 light_cosatt[8];
    vec4 light_distatt[8];
    vec4 light_pos[8];
    vec4 light_dir[8];
    vec4 mat_col[2];
    vec4 amb_col[2];
    vec4 proj[2];
    vec4 depth;
    ivec4 post_idx[8];
    ivec4 tev_reg[4];
    ivec4 tev_konst[4];
    ivec4 alpha_ref;
    vec4 tex_scale[8];
    vec4 tex_size[8];
    vec4 fog[4];
    ivec4 const_alpha;
    vec4 ind_mtx[6];
    ivec4 ind_scale[4];
};
)";

}  // namespace

// ---------------------------------------------------------------------------
// Vertex shader: GX transform unit (XF).

std::string vertex_shader(const VSKey& k) {
    Out o;
    o("#version 330 core\n%s", kUniformBlock);
    // Every shader must compute bit-identical depth for the same vertices:
    // the game draws many surfaces in several passes (base, lightmap, shadow,
    // detail) with an EQUAL/LEQUAL depth test, and without this the compiler
    // may evaluate the position differently per shader, which shows up as
    // dark, blotchy or checkered z-fighting on those surfaces.
    o("invariant gl_Position;\n");
    o("in vec3 a_pos;\nin vec3 a_nrm;\nin vec3 a_binrm;\nin vec3 a_tangent;\n");
    o("in vec4 a_col0;\nin vec4 a_col1;\n");
    o("in uvec4 a_mtx0;\nin uvec4 a_mtx1;\nin uvec4 a_mtx2;\n");
    for (int i = 0; i < 8; i++) o("in vec2 a_tex%d;\n", i);
    o("out vec4 v_col0;\nout vec4 v_col1;\n");
    for (int i = 0; i < 8; i++) o("out vec3 v_tex%d;\n", i);
    o("\nvoid main() {\n");
    o("  int pi = int(a_mtx0.x);\n");
    o("  vec4 p = vec4(a_pos, 1.0);\n");
    o("  vec3 vpos = vec3(dot(xf_mtx[pi], p), dot(xf_mtx[pi + 1], p), dot(xf_mtx[pi + 2], p));\n");
    if (k.has_nrm) {
        o("  vec3 n = vec3(dot(xf_nrm[pi & 31].xyz, a_nrm), dot(xf_nrm[(pi + 1) & 31].xyz, a_nrm),"
          " dot(xf_nrm[(pi + 2) & 31].xyz, a_nrm));\n");
        o("  n = length(n) > 0.0 ? normalize(n) : n;\n");
    } else {
        o("  vec3 n = vec3(0.0, 0.0, 1.0);\n");
    }
    // Projection, then GX depth (24-bit window z = zoff + zscale * z/w) mapped
    // to GL clip space. GL rows are EFB rows, so y is flipped.
    o("  vec4 clip;\n");
    o("  if (proj[1].z == 0.0)\n");
    o("    clip = vec4(proj[0].x * vpos.x + proj[0].y * vpos.z, proj[0].z * vpos.y + proj[0].w * vpos.z,"
      " proj[1].x * vpos.z + proj[1].y, -vpos.z);\n");
    o("  else\n");
    o("    clip = vec4(proj[0].x * vpos.x + proj[0].y, proj[0].z * vpos.y + proj[0].w,"
      " proj[1].x * vpos.z + proj[1].y, 1.0);\n");
    o("  gl_Position = vec4(clip.x, -clip.y, 2.0 * (depth.y * clip.w + depth.x * clip.z) / 16777215.0 - clip.w,"
      " clip.w);\n");

    // Vertex colors (missing colors read as white).
    o("  vec4 vc0 = %s;\n", (k.has_col & 1) ? "a_col0" : "vec4(1.0)");
    o("  vec4 vc1 = %s;\n", (k.has_col & 2) ? "a_col1" : "vec4(1.0)");

    // Lighting: chan_ctrl[0..1] color, [2..3] alpha.
    for (int c = 0; c < 4; c++) {
        uint32_t ctrl = k.chan_ctrl[c];
        int ch = c & 1;
        bool alpha = c >= 2;
        const char* comp = alpha ? "a" : "rgb";
        const char* vc = ch ? "vc1" : "vc0";
        o("  %s lit%d;\n", alpha ? "float" : "vec3", c);
        o("  {\n");
        o("    %s mat = %s;\n", alpha ? "float" : "vec3",
          (ctrl & 1) ? (std::string(vc) + "." + comp).c_str() : (std::string("mat_col[") + char('0' + ch) + "]." + comp).c_str());
        if (ctrl & 2) {
            o("    %s acc = %s;\n", alpha ? "float" : "vec3",
              (ctrl & 0x40) ? (std::string(vc) + "." + comp).c_str()
                            : (std::string("amb_col[") + char('0' + ch) + "]." + comp).c_str());
            uint32_t mask = ((ctrl >> 2) & 15) | (((ctrl >> 11) & 15) << 4);
            uint32_t diff = (ctrl >> 7) & 3, attn = (ctrl >> 9) & 3;
            for (int l = 0; l < 8; l++) {
                if (!(mask & (1u << l))) continue;
                o("    {\n");
                if (attn == 1) {  // specular
                    o("      vec3 ldir = normalize(light_pos[%d].xyz - vpos);\n", l);
                    o("      float at = dot(n, ldir) >= 0.0 ? max(0.0, dot(n, light_dir[%d].xyz)) : 0.0;\n", l);
                    o("      vec3 ca = light_cosatt[%d].xyz;\n", l);
                    o("      vec3 da = %s(light_distatt[%d].xyz);\n", diff == 0 ? "" : "normalize", l);
                    o("      at = max(0.0, dot(ca, vec3(1.0, at, at * at))) / dot(da, vec3(1.0, at, at * at));\n");
                } else if (attn == 3) {  // spot
                    o("      vec3 ldir = light_pos[%d].xyz - vpos;\n", l);
                    o("      float d2 = dot(ldir, ldir), d = sqrt(d2);\n");
                    o("      ldir = d > 0.0 ? ldir / d : n;\n");
                    o("      float at = max(0.0, dot(ldir, light_dir[%d].xyz));\n", l);
                    o("      at = max(0.0, dot(light_cosatt[%d].xyz, vec3(1.0, at, at * at))) /"
                      " dot(light_distatt[%d].xyz, vec3(1.0, d, d2));\n", l, l);
                } else {
                    o("      vec3 ldir = normalize(light_pos[%d].xyz - vpos);\n", l);
                    o("      float at = 1.0;\n");
                }
                const char* df = diff == 0 ? "1.0" : diff == 1 ? "dot(ldir, n)" : "max(0.0, dot(ldir, n))";
                o("      acc += at * %s * light_col[%d].%s;\n", df, l, comp);
                o("    }\n");
            }
            o("    lit%d = mat * clamp(acc, 0.0, 1.0);\n", c);
        } else {
            o("    lit%d = mat;\n", c);
        }
        o("  }\n");
    }
    if (k.num_chans >= 1) o("  v_col0 = vec4(lit0, lit2);\n");
    else o("  v_col0 = vec4(0.0);\n");
    if (k.num_chans >= 2) o("  v_col1 = vec4(lit1, lit3);\n");
    else o("  v_col1 = vec4(0.0);\n");

    // Texture coordinate generation.
    const char* mtx_of[8] = {"a_mtx0.y", "a_mtx0.z", "a_mtx0.w", "a_mtx1.x",
                             "a_mtx1.y", "a_mtx1.z", "a_mtx1.w", "a_mtx2.x"};
    for (uint32_t i = 0; i < 8; i++) {
        if (i >= k.num_texgens) {
            o("  v_tex%u = vec3(0.0, 0.0, 1.0);\n", i);
            continue;
        }
        uint32_t info = k.texgen[i];
        uint32_t proj = (info >> 1) & 1, inform = (info >> 2) & 1, type = (info >> 4) & 7, src = (info >> 7) & 31;
        uint32_t emb_src = (info >> 12) & 7;
        o("  {\n");
        switch (src) {
        case 0: o("    vec4 s = vec4(a_pos, 1.0);\n"); break;
        case 1: o("    vec4 s = vec4(a_nrm, 1.0);\n"); break;
        case 3: o("    vec4 s = vec4(a_tangent, 1.0);\n"); break;
        case 4: o("    vec4 s = vec4(a_binrm, 1.0);\n"); break;
        default:
            if (src >= 5 && src <= 12) o("    vec4 s = vec4(a_tex%u, 1.0, 1.0);\n", src - 5);
            else o("    vec4 s = vec4(0.0, 0.0, 1.0, 1.0);\n");
            break;
        }
        if (inform == 0) o("    s.z = 1.0;\n");
        o("    vec3 c;\n");
        if (type == 0) {
            o("    int ti = int(%s);\n", mtx_of[i]);
            if (proj) o("    c = vec3(dot(xf_mtx[ti], s), dot(xf_mtx[ti + 1], s), dot(xf_mtx[ti + 2], s));\n");
            else o("    c = vec3(dot(xf_mtx[ti], s), dot(xf_mtx[ti + 1], s), 1.0);\n");
        } else if (type == 1) {
            // Emboss: offset by the light vector is approximated as no offset.
            o("    c = %s;\n", emb_src < i ? ("v_tex" + std::to_string(emb_src)).c_str() : "vec3(s.xy, 1.0)");
        } else if (type == 2) {
            o("    c = vec3(v_col0.rg, 1.0);\n");
        } else {
            o("    c = vec3(v_col1.rg, 1.0);\n");
        }
        if (k.dual_tex) {
            if (k.post_normalize & (1u << i)) o("    c = normalize(c);\n");
            o("    int pp = post_idx[%u].x;\n", i);
            o("    vec4 c4 = vec4(c, 1.0);\n");
            o("    c = vec3(dot(xf_post[pp], c4), dot(xf_post[pp + 1], c4), dot(xf_post[pp + 2], c4));\n");
        }
        o("    v_tex%u = c;\n", i);
        o("  }\n");
    }
    o("}\n");
    return o.s;
}

// ---------------------------------------------------------------------------
// Fragment shader: TEV.

namespace {

const char* color_input(uint32_t v) {
    static const char* t[16] = {
        "prev.rgb", "prev.aaa", "c0.rgb", "c0.aaa", "c1.rgb", "c1.aaa", "c2.rgb", "c2.aaa",
        "tex.rgb", "tex.aaa", "ras.rgb", "ras.aaa", "ivec3(255)", "ivec3(128)", "konst.rgb", "ivec3(0)",
    };
    return t[v & 15];
}

const char* alpha_input(uint32_t v) {
    static const char* t[8] = {"prev.a", "c0.a", "c1.a", "c2.a", "tex.a", "ras.a", "konst.a", "0"};
    return t[v & 7];
}

const char* dest_reg(uint32_t v) {
    static const char* t[4] = {"prev", "c0", "c1", "c2"};
    return t[v & 3];
}

std::string konst_color(uint32_t sel) {
    static const int frac[8] = {255, 223, 191, 159, 128, 96, 64, 32};
    if (sel < 8) return "ivec3(" + std::to_string(frac[sel]) + ")";
    if (sel >= 12 && sel <= 15) return "tev_konst[" + std::to_string(sel - 12) + "].rgb";
    if (sel >= 16) {
        static const char comps[4] = {'r', 'g', 'b', 'a'};
        return "ivec3(tev_konst[" + std::to_string((sel - 16) & 3) + "]." + comps[(sel - 16) / 4] + ")";
    }
    return "ivec3(255)";
}

std::string konst_alpha(uint32_t sel) {
    static const int frac[8] = {255, 223, 191, 159, 128, 96, 64, 32};
    if (sel < 8) return std::to_string(frac[sel]);
    if (sel >= 16) {
        static const char comps[4] = {'r', 'g', 'b', 'a'};
        return "tev_konst[" + std::to_string((sel - 16) & 3) + "]." + comps[(sel - 16) / 4];
    }
    return "255";
}

std::string swizzle(const FSKey& k, uint32_t table) {
    // Swap table i: KSEL[2i] bits 0-1 (r), 2-3 (g); KSEL[2i+1] bits 0-1 (b), 2-3 (a).
    static const char comps[4] = {'r', 'g', 'b', 'a'};
    uint32_t a = k.ksel[table * 2], b = k.ksel[table * 2 + 1];
    std::string s;
    s += comps[a & 3];
    s += comps[(a >> 2) & 3];
    s += comps[b & 3];
    s += comps[(b >> 2) & 3];
    return s;
}

}  // namespace

std::string fragment_shader(const FSKey& k) {
    Out o;
    o("#version 330 core\n%s", kUniformBlock);
    for (int i = 0; i < 8; i++) o("uniform sampler2D s_tex%d;\n", i);
    o("in vec4 v_col0;\nin vec4 v_col1;\n");
    for (int i = 0; i < 8; i++) o("in vec3 v_tex%d;\n", i);
    o("layout(location = 0, index = 0) out vec4 o_col;\n");
    o("layout(location = 0, index = 1) out vec4 o_blend;\n");
    o(R"(
ivec3 tev_op(ivec3 a, ivec3 b, ivec3 c, ivec3 d, int bias, int sub, int scale, int clampv) {
    a &= 255; b &= 255; c &= 255;
    c += c >> 7;
    ivec3 lerp = a * (256 - c) + b * c;
    ivec3 v = (d << 8) + (sub != 0 ? -lerp : lerp) + ivec3(bias << 8);
    if (scale == 0) v = (v + 128) >> 8;
    else if (scale == 1) v = (v + 64) >> 7;
    else if (scale == 2) v = (v + 32) >> 6;
    else v = (v + 256) >> 9;
    return clampv != 0 ? clamp(v, 0, 255) : clamp(v, -1024, 1023);
}
int tev_op_a(int a, int b, int c, int d, int bias, int sub, int scale, int clampv) {
    return tev_op(ivec3(a), ivec3(b), ivec3(c), ivec3(d), bias, sub, scale, clampv).x;
}
bool alpha_test(int op, int a, int ref) {
    if (op == 0) return false;
    if (op == 1) return a < ref;
    if (op == 2) return a == ref;
    if (op == 3) return a <= ref;
    if (op == 4) return a > ref;
    if (op == 5) return a != ref;
    if (op == 6) return a >= ref;
    return true;
}
)");
    o("void main() {\n");
    o("  ivec4 prev = tev_reg[0], c0 = tev_reg[1], c1 = tev_reg[2], c2 = tev_reg[3];\n");
    o("  ivec4 col0 = ivec4(round(clamp(v_col0, 0.0, 1.0) * 255.0));\n");
    o("  ivec4 col1 = ivec4(round(clamp(v_col1, 0.0, 1.0) * 255.0));\n");
    o("  ivec4 tex, ras, konst;\n");
    uint32_t n = k.num_stages ? k.num_stages : 1;

    // Indirect texturing (GX "bump" unit). As on hardware, texture
    // coordinates are fixed point here: texels (coordinate * the texcoord's
    // scale) in 1/128 units. Each indirect stage samples its map at its
    // coordinate (scaled down by RAS1_SS) and yields s,t,u = alpha, blue,
    // green; a TEV stage's indirect command turns those into an offset
    // (static matrix, or dynamic S/T matrix), wraps the regular coordinate
    // and adds the two (optionally onto the previous stage's coordinate).
    const bool ind = k.num_ind > 0;
    const uint32_t ntc = std::min<uint32_t>(k.num_texgens, 8);
    if (ind) {
        o("  ivec2 tevcoord = ivec2(0);\n  int alphabump = 0;\n");
        for (uint32_t i = 0; i < ntc; i++) {
            o("  ivec2 fp%u = ivec2((v_tex%u.z != 0.0 ? v_tex%u.xy / v_tex%u.z : v_tex%u.xy) * tex_scale[%u].xy * 128.0);\n",
              i, i, i, i, i, i);
        }
        for (uint32_t i = 0; i < k.num_ind && i < 4; i++) {
            uint32_t map = (k.ind_ref >> (6 * i)) & 7, coord = (k.ind_ref >> (6 * i + 3)) & 7;
            std::string fp = coord < ntc ? "fp" + std::to_string(coord) : "ivec2(0)";
            o("  ivec3 iind%u = ivec4(round(texture(s_tex%u, vec2(%s >> ind_scale[%u].xy) / 128.0 / tex_size[%u].xy) * 255.0)).abg;\n",
              i, map, fp.c_str(), i, map);
        }
    }
    for (uint32_t s = 0; s < n; s++) {
        uint32_t ce = k.color_env[s], ae = k.alpha_env[s];
        uint32_t tref = (k.tref[s / 2] >> ((s & 1) * 12)) & 0xFFF;
        uint32_t map = tref & 7, coord = (tref >> 3) & 7, tex_en = (tref >> 6) & 1, chan = (tref >> 7) & 7;
        uint32_t ks = k.ksel[s / 2];
        uint32_t kc = (s & 1) ? (ks >> 14) & 31 : (ks >> 4) & 31;
        uint32_t ka = (s & 1) ? (ks >> 19) & 31 : (ks >> 9) & 31;
        o("  // stage %u\n  {\n", s);
        // Indirect command (IND_CMDn).
        uint32_t ic = k.ind_cmd[s];
        uint32_t bt = ic & 3, ifmt = (ic >> 2) & 3, ibias = (ic >> 4) & 7, bs = (ic >> 7) & 3, mid = (ic >> 9) & 15;
        uint32_t sw = (ic >> 13) & 7, tw = (ic >> 16) & 7, addprev = (ic >> 20) & 1;
        bool has_ind = ind && bt < k.num_ind;
        std::string fpc = coord < ntc ? "fp" + std::to_string(coord) : "ivec2(0)";
        if (has_ind) {
            // Formats 8/5/4/3 bits: the offset is the component's top bits, the
            // bump alpha its low bits (moved to the top, 5 bits kept).
            static const int fmt_shift[4] = {0, 3, 4, 5}, alpha_shift[4] = {0, 5, 4, 3};
            o("  {\n    ivec3 ic = iind%u >> %d;\n", bt, fmt_shift[ifmt]);
            for (int c = 0; c < 3; c++)
                if (ibias & (1u << c)) o("    ic.%c += %d;\n", "xyz"[c], ifmt == 0 ? -128 : 1);
            if (bs) o("    alphabump = (iind%u.%c << %d) & 248;\n", bt, "xyz"[bs - 1], alpha_shift[ifmt]);
            int m = -1;
            if (mid >= 1 && mid <= 3) {
                m = (int)mid - 1;
                o("    ivec4 m0 = ivec4(ind_mtx[%d]), m1 = ivec4(ind_mtx[%d]);\n", 2 * m, 2 * m + 1);
                o("    ivec2 it = ivec2(m0.x * ic.x + m0.y * ic.y + m0.z * ic.z, m1.x * ic.x + m1.y * ic.y + m1.z * ic.z) >> 3;\n");
            } else if (mid >= 5 && mid <= 7) {
                m = (int)mid - 5;
                o("    ivec2 it = (%s * ic.xx) >> 8;\n", fpc.c_str());
            } else if (mid >= 9 && mid <= 11) {
                m = (int)mid - 9;
                o("    ivec2 it = (%s * ic.yy) >> 8;\n", fpc.c_str());
            } else {
                o("    ivec2 it = ivec2(0);\n");
            }
            if (m >= 0) o("    int sh = int(ind_mtx[%d].w);\n    it = sh >= 0 ? (it >> sh) : (it << -sh);\n", 2 * m);
            auto wrap = [&](uint32_t w, char c) {
                if (w == 0) return fpc + "." + c;
                if (w >= 6) return std::string("0");
                return "(" + fpc + "." + c + " & " + std::to_string((256 >> (w - 1)) * 128 - 1) + ")";
            };
            o("    tevcoord = %sivec2(%s, %s) + it;\n", addprev ? "tevcoord + " : "", wrap(sw, 'x').c_str(), wrap(tw, 'y').c_str());
            o("    tevcoord = (tevcoord << 8) >> 8;\n  }\n");
        } else if (ind) {
            o("  tevcoord = %s;\n", tex_en ? fpc.c_str() : "ivec2(0)");
        }
        // Debug: SKATEIT_DEBUG_TEXOFF=<mask> reads the masked texture maps as white.
        static const unsigned tex_off = getenv("SKATEIT_DEBUG_TEXOFF") ? (unsigned)strtoul(getenv("SKATEIT_DEBUG_TEXOFF"), nullptr, 0) : 0;
        if (tex_en && (tex_off & (1u << map))) {
            o("  tex = ivec4(255);\n");
        } else if (tex_en && has_ind) {
            o("  tex = ivec4(round(texture(s_tex%u, vec2(tevcoord) / 128.0 / tex_size[%u].xy) * 255.0)).%s;\n", map, map,
              swizzle(k, (ae >> 2) & 3).c_str());
        } else if (tex_en) {
            o("  {\n");
            if (k.tex_proj & (1u << coord))
                o("    vec2 uv = v_tex%u.z != 0.0 ? v_tex%u.xy / v_tex%u.z : v_tex%u.xy;\n", coord, coord, coord, coord);
            else
                o("    vec2 uv = v_tex%u.xy;\n", coord);
            o("    uv = uv * tex_scale[%u].xy / tex_size[%u].xy;\n", coord, map);
            o("    tex = ivec4(round(texture(s_tex%u, uv) * 255.0)).%s;\n", map, swizzle(k, (ae >> 2) & 3).c_str());
            o("  }\n");
        } else {
            o("  tex = ivec4(255);\n");
        }
        switch (chan) {
        case 0: o("  ras = col0.%s;\n", swizzle(k, ae & 3).c_str()); break;
        case 1: o("  ras = col1.%s;\n", swizzle(k, ae & 3).c_str()); break;
        case 5: o("  ras = ivec4(%s);\n", ind ? "alphabump" : "0"); break;                        // bump alpha
        case 6: o("  ras = ivec4(%s);\n", ind ? "alphabump | (alphabump >> 5)" : "0"); break;  // normalized
        default: o("  ras = ivec4(0);\n"); break;
        }
        o("  konst = ivec4(%s, %s);\n", konst_color(kc).c_str(), konst_alpha(ka).c_str());

        // Color combiner.
        {
            uint32_t d = ce & 15, c = (ce >> 4) & 15, b = (ce >> 8) & 15, a = (ce >> 12) & 15;
            uint32_t bias = (ce >> 16) & 3, sub = (ce >> 18) & 1, clampv = (ce >> 19) & 1, scale = (ce >> 20) & 3;
            uint32_t dest = (ce >> 22) & 3;
            if (bias != 3) {
                int bv = bias == 1 ? 128 : bias == 2 ? -128 : 0;
                o("  ivec3 rc = tev_op(%s, %s, %s, %s, %d, %u, %u, %u);\n", color_input(a), color_input(b),
                  color_input(c), color_input(d), bv, sub, scale, clampv);
            } else {
                uint32_t op = (scale << 1) | sub;
                o("  ivec3 rc;\n  {\n    ivec3 A = %s & 255, B = %s & 255;\n", color_input(a), color_input(b));
                switch (op) {
                case 0: o("    bool t = A.r > B.r; rc = t ? %s : ivec3(0);\n", color_input(c)); break;
                case 1: o("    bool t = A.r == B.r; rc = t ? %s : ivec3(0);\n", color_input(c)); break;
                case 2: o("    bool t = (A.g * 256 + A.r) > (B.g * 256 + B.r); rc = t ? %s : ivec3(0);\n", color_input(c)); break;
                case 3: o("    bool t = (A.g * 256 + A.r) == (B.g * 256 + B.r); rc = t ? %s : ivec3(0);\n", color_input(c)); break;
                case 4: o("    bool t = (A.b * 65536 + A.g * 256 + A.r) > (B.b * 65536 + B.g * 256 + B.r); rc = t ? %s : ivec3(0);\n", color_input(c)); break;
                case 5: o("    bool t = (A.b * 65536 + A.g * 256 + A.r) == (B.b * 65536 + B.g * 256 + B.r); rc = t ? %s : ivec3(0);\n", color_input(c)); break;
                case 6: o("    rc = ivec3(greaterThan(A, B)) * %s;\n", color_input(c)); break;
                default: o("    rc = ivec3(equal(A, B)) * %s;\n", color_input(c)); break;
                }
                o("    rc += %s;\n", color_input(d));
                o("    rc = %s;\n  }\n", clampv ? "clamp(rc, 0, 255)" : "clamp(rc, -1024, 1023)");
            }
            o("  ivec3 rc_dest = rc;\n");
            (void)dest;
        }
        // Alpha combiner.
        {
            uint32_t d = (ae >> 4) & 7, c = (ae >> 7) & 7, b = (ae >> 10) & 7, a = (ae >> 13) & 7;
            uint32_t bias = (ae >> 16) & 3, sub = (ae >> 18) & 1, clampv = (ae >> 19) & 1, scale = (ae >> 20) & 3;
            if (bias != 3) {
                int bv = bias == 1 ? 128 : bias == 2 ? -128 : 0;
                o("  int ra = tev_op_a(%s, %s, %s, %s, %d, %u, %u, %u);\n", alpha_input(a), alpha_input(b),
                  alpha_input(c), alpha_input(d), bv, sub, scale, clampv);
            } else {
                uint32_t op = (scale << 1) | sub;
                // Alpha compare modes use the color channels of A/B for the
                // wider compares; only the 8-bit alpha modes are common.
                o("  int ra;\n  {\n    int A = %s & 255, B = %s & 255;\n", alpha_input(a), alpha_input(b));
                if (op == 6) o("    ra = A > B ? %s : 0;\n", alpha_input(c));
                else if (op == 7) o("    ra = A == B ? %s : 0;\n", alpha_input(c));
                else if (op & 1) o("    ra = A == B ? %s : 0;\n", alpha_input(c));
                else o("    ra = A > B ? %s : 0;\n", alpha_input(c));
                o("    ra += %s;\n", alpha_input(d));
                o("    ra = %s;\n  }\n", clampv ? "clamp(ra, 0, 255)" : "clamp(ra, -1024, 1023)");
            }
        }
        o("  %s.rgb = rc_dest;\n", dest_reg((ce >> 22) & 3));
        o("  %s.a = ra;\n", dest_reg((ae >> 22) & 3));
        o("  }\n");
    }

    // Alpha test (BP 0xF3: comp0 bits 16-18, comp1 19-21, logic 22-23).
    {
        uint32_t ac = k.alpha_cmp;
        uint32_t op0 = ac & 7, op1 = (ac >> 3) & 7, logic = (ac >> 6) & 3;
        o("  int fa = prev.a & 255;\n");
        o("  bool t0 = alpha_test(%u, fa, alpha_ref.x), t1 = alpha_test(%u, fa, alpha_ref.y);\n", op0, op1);
        const char* lg = logic == 0 ? "t0 && t1" : logic == 1 ? "t0 || t1" : logic == 2 ? "t0 != t1" : "t0 == t1";
        if (!(op0 == 7 && op1 == 7))
            o("  if (!(%s)) discard;\n", lg);
    }

    o("  vec4 outc = vec4(clamp(prev, 0, 255)) / 255.0;\n");

    // Fog (BP 0xF1: projection bit 20, function bits 21-23).
    uint32_t fsel = (k.fog_type >> 1) & 7, fproj = k.fog_type & 1;
    if (fsel) {
        o("  {\n");
        o("    float zs = gl_FragCoord.z * 16777215.0;\n");
        if (fproj == 0)
            o("    float ze = fog[0].x * 16777216.0 / (fog[0].y - floor(zs / exp2(fog[0].z)));\n");
        else
            o("    float ze = fog[0].x * zs / 16777215.0;\n");
        o("    float f = clamp(ze - fog[0].w, 0.0, 1.0);\n");
        switch (fsel) {
        case 4: o("    f = 1.0 - exp2(-8.0 * f);\n"); break;
        case 5: o("    f = 1.0 - exp2(-8.0 * f * f);\n"); break;
        case 6: o("    f = exp2(-8.0 * (1.0 - f));\n"); break;
        case 7: o("    f = exp2(-8.0 * (1.0 - f) * (1.0 - f));\n"); break;
        default: break;
        }
        o("    outc.rgb = mix(outc.rgb, fog[1].rgb, f);\n");
        o("  }\n");
    }

    o("  o_blend = vec4(outc.a);\n");
    if (k.dst_alpha) o("  outc.a = float(const_alpha.y) / 255.0;\n");
    o("  o_col = outc;\n");
    o("}\n");
    return o.s;
}

}  // namespace shadergen
