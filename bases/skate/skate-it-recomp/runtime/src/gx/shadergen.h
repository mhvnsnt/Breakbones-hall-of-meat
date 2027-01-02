#pragma once
#include <cstdint>
#include <string>
#include <vector>

// GLSL generation for the GX transform unit (vertex shader) and TEV
// (fragment shader). Keys hold only state that changes generated code;
// everything else is passed through the GX uniform block (UniformData).
namespace shadergen {

struct VSKey {
    uint32_t num_chans = 0;
    uint32_t chan_ctrl[4] = {};  // color0, color1, alpha0, alpha1
    uint32_t num_texgens = 0;
    uint32_t texgen[8] = {};
    uint32_t dual_tex = 0;
    uint32_t post_normalize = 0;  // bit per texgen
    uint32_t has_nrm = 0, has_col = 0;  // has_col: bit0 color0, bit1 color1
    bool operator==(const VSKey&) const = default;
};

struct FSKey {
    uint32_t num_stages = 0;
    uint32_t num_texgens = 0;
    uint32_t color_env[16] = {}, alpha_env[16] = {};
    uint32_t tref[8] = {};
    uint32_t ksel[8] = {};
    uint32_t alpha_cmp = 0;  // BP 0xF3 bits 16-23
    uint32_t fog_type = 0;   // BP 0xF1 bits 20-23
    uint32_t ind_cmd[16] = {};
    uint32_t num_ind = 0, ind_ref = 0;
    uint32_t tex_proj = 0;  // bit per texcoord: STQ (divide by q)
    uint32_t dst_alpha = 0;
    bool operator==(const FSKey&) const = default;
};

// std140 uniform block shared by all programs (binding 0).
struct alignas(16) UniformData {
    float xf_mtx[64][4];
    float xf_nrm[32][4];
    float xf_post[64][4];
    float light_col[8][4];
    float light_cosatt[8][4];
    float light_distatt[8][4];
    float light_pos[8][4];
    float light_dir[8][4];
    float mat_col[2][4];
    float amb_col[2][4];
    float proj[2][4];    // p0..p5, type
    float depth[4];      // zscale, zoffset
    int32_t post_idx[8][4];
    int32_t tev_reg[4][4];
    int32_t tev_konst[4][4];
    int32_t alpha_ref[4];
    float tex_scale[8][4];  // per texcoord: s, t scale factors (texcoord units)
    float tex_size[8][4];   // per texmap: width, height
    float fog[4][4];        // a, b_mag, b_shift, c ; color ; range
    int32_t const_alpha[4];
    float ind_mtx[3][2][4];
    int32_t ind_scale[4][4];  // per indirect stage: s shift, t shift
};

std::string vertex_shader(const VSKey& k);
std::string fragment_shader(const FSKey& k);

// Vertex attribute locations.
enum Attr { A_POS, A_NRM, A_BINRM, A_TANGENT, A_COL0, A_COL1, A_MTX0, A_MTX1, A_MTX2, A_TEX0 };

}  // namespace shadergen
