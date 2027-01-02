#include "vita/skin_kernel.h"

#include <array>
#include <cmath>

#if !defined(AMR_NEON_PORTABLE) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
#include <arm_neon.h>
#define AMR_SKIN_LINES_NEON 1
#endif

namespace amr::vita {
namespace {

// Smallest squared stretch of a regular bone. With the squared length that
// AliceMesh::unit_normals promises, one bone alone stays above kShortNormal.
constexpr float kUnitStretch = 5200.f;
static_assert(kUnitNormal * kUnitStretch > kShortNormal * 1.1f, "a rigid vertex is never short");

// The blend factors of one weight out of 255, rounded as PackedSkinVertex and
// skin_split_range round them. A full weight multiplies by exactly one.
struct alignas(8) Factor {
    float position, normal;
};
constexpr auto kFactors = [] {
    std::array<Factor, 256> f{};
    for (int w = 0; w < 256; ++w)
        f[size_t(w)] = {float(w) * kWeights.scale[255] / 255.0f, kWeights.weight[w] * kWeights.recip[255]};
    f[255].normal = 1.f;
    return f;
}();

void pack_short_normal(AliceDrawVertex* out, float x, float y, float z) {
    if (x*x + y*y + z*z < kShortNormal) alice_pack_normal(x, y, z, &out->nx, &out->ny, &out->nz);
}

#if AMR_SKIN_LINES_NEON

inline uint32x2_t load_uv(const SkinLine* v) {
    return vreinterpret_u32_u8(vld1_u8(reinterpret_cast<const uint8_t*>(&v->u)));  // u, v, run
}
inline float32x4_t load_head(const SkinLine* v) {
    return vreinterpretq_f32_u8(vld1q_u8(reinterpret_cast<const uint8_t*>(v)));  // x, y, z, normal bytes
}
// Two halves of 16 output bytes. GCC builds a three-register list on the stack,
// so the loops store quads.
inline void store(uint8_t* out, uint32x2_t a, uint32x2_t b) {
    vst1q_u8(out, vreinterpretq_u8_u32(vcombine_u32(a, b)));
}

// Group two adjacent columns in one ARMv7 load. Clang needs independent
// loads to schedule the columns without spilling during a blend.
inline float32x4x2_t load_pair(const float (*columns)[4]) {
#if defined(__clang__)
    return {{vld1q_f32(columns[0]), vld1q_f32(columns[1])}};
#else
    return vld1q_f32_x2(columns[0]);
#endif
}

struct Column {
    float32x4_t position, normal;
};
inline Column transform(const SkinBone& b, float32x2_t xy, float32x2_t zw, float32x2_t nxy, float32x2_t nz) {
    const auto p01 = load_pair(b.position);
    auto p = vmulq_lane_f32(p01.val[0], xy, 0);
    const auto n01 = load_pair(b.normal);
    auto n = vmulq_lane_f32(n01.val[0], nxy, 0);
    p = vmlaq_lane_f32(p, p01.val[1], xy, 1);
    n = vmlaq_lane_f32(n, n01.val[1], nxy, 1);
    const auto p23 = vld1q_f32_x2(b.position[2]);
    p = vmlaq_lane_f32(p, p23.val[0], zw, 0);
    n = vmlaq_lane_f32(n, vld1q_f32(b.normal[2]), nz, 0);
    return {vaddq_f32(p, p23.val[1]), n};
}

// Prefetch hints near the tail may point beyond the allocated lines.
inline void prefetch(const SkinLine* line, size_t ahead) {
    __builtin_prefetch(reinterpret_cast<const void*>(uintptr_t(line) + ahead * sizeof(SkinLine)));
}

[[gnu::always_inline]] inline
void rigid_run(const SkinLine* v, const SkinBone& b, uint8_t* out, size_t run) {
    // Four vertices of one bone, one component per register.
    const auto bias = vdupq_n_f32(128.f), minus_one = vdupq_n_f32(-1.f);
    const auto unpack = vdup_n_f32(1.f / 127.5f);
    constexpr size_t kStride = sizeof(AliceDrawVertex);
    // Load in order of use. GCC otherwise reloads more of the palette in each quad.
    const auto r0 = vld1q_f32(b.normal[0]), r1 = vld1q_f32(b.normal[1]), r2 = vld1q_f32(b.normal[2]);
    const auto c0 = vld1q_f32(b.position[0]), c1 = vld1q_f32(b.position[1]);
    const auto c2 = vld1q_f32(b.position[2]), c3 = vld1q_f32(b.position[3]);
    for (; run >= 4; run -= 4, v += 4, out += 4 * kStride) {
        prefetch(v, 6);
        prefetch(v, 7);
        prefetch(v, 8);
        prefetch(v, 9);
        const auto t0 = vtrnq_f32(load_head(v), load_head(v + 1));
        const auto t1 = vtrnq_f32(load_head(v + 2), load_head(v + 3));
        const auto x = vcombine_f32(vget_low_f32(t0.val[0]), vget_low_f32(t1.val[0]));
        const auto y = vcombine_f32(vget_low_f32(t0.val[1]), vget_low_f32(t1.val[1]));
        const auto z = vcombine_f32(vget_high_f32(t0.val[0]), vget_high_f32(t1.val[0]));
        const auto w = vreinterpretq_u32_f32(
            vcombine_f32(vget_high_f32(t0.val[1]), vget_high_f32(t1.val[1])));
        // Pack normals before transforming the three position vectors.
        const auto component = [&](uint32x4_t top) {
            return vmlaq_lane_f32(minus_one, vcvtq_f32_u32(vshrq_n_u32(top, 24)), unpack, 0);
        };
        const auto bx = component(vshlq_n_u32(w, 24));
        const auto by = component(vshlq_n_u32(w, 16));
        const auto bz = component(vshlq_n_u32(w, 8));
#define AMR_SKIN_ROW(component, half, lane)                                   \
    auto n##component = vmulq_lane_f32(bx, half(r0), lane);                   \
    n##component = vmlaq_lane_f32(n##component, by, half(r1), lane);          \
    n##component = vmlaq_lane_f32(n##component, bz, half(r2), lane);          \
    const auto q##component = vcvtq_u32_f32(vaddq_f32(bias, n##component));
        AMR_SKIN_ROW(x, vget_low_f32, 0)
        AMR_SKIN_ROW(y, vget_low_f32, 1)
        AMR_SKIN_ROW(z, vget_high_f32, 0)
#undef AMR_SKIN_ROW
        // The low byte of each component, and a clear fourth byte.
        auto packed = vsliq_n_u32(vsliq_n_u32(qx, qy, 8), qz, 16);
        packed = vandq_u32(packed, vdupq_n_u32(0xffffffu));
        // One times the translation, so that it stays a lane operand:
        // a duplicated copy of each lane would spill the palette.
        const auto one = vdupq_n_f32(1.f);
#define AMR_SKIN_ROW(component, half, lane)                                   \
    auto p##component = vmulq_lane_f32(x, half(c0), lane);                    \
    p##component = vmlaq_lane_f32(p##component, y, half(c1), lane);           \
    p##component = vmlaq_lane_f32(p##component, z, half(c2), lane);           \
    p##component = vmlaq_lane_f32(p##component, one, half(c3), lane);
        AMR_SKIN_ROW(x, vget_low_f32, 0)
        AMR_SKIN_ROW(y, vget_low_f32, 1)
        AMR_SKIN_ROW(z, vget_high_f32, 0)
#undef AMR_SKIN_ROW
        const auto uv01 = vtrn_u32(load_uv(v), load_uv(v + 1)).val[0];
        const auto uv23 = vtrn_u32(load_uv(v + 2), load_uv(v + 3)).val[0];
        // Back to four vertices, written in address order.
        const auto xy = vtrnq_u32(vreinterpretq_u32_f32(px), vreinterpretq_u32_f32(py));
        const auto zuv = vtrnq_u32(vreinterpretq_u32_f32(pz), vcombine_u32(uv01, uv23));
        const auto n = vtrnq_u32(packed, vdupq_n_u32(0));
        store(out, vget_low_u32(xy.val[0]), vget_low_u32(zuv.val[0]));
        store(out + 16, vget_low_u32(n.val[0]), vget_low_u32(xy.val[1]));
        store(out + 32, vget_low_u32(zuv.val[1]), vget_low_u32(n.val[1]));
        store(out + 48, vget_high_u32(xy.val[0]), vget_high_u32(zuv.val[0]));
        store(out + 64, vget_high_u32(n.val[0]), vget_high_u32(xy.val[1]));
        store(out + 80, vget_high_u32(zuv.val[1]), vget_high_u32(n.val[1]));
    }
}

// True when a blended normal came near the short limit. The Cortex-A9 stops
// for a value that goes from a vector register to the core, so the loop only
// gathers the tests. Only the normal components can need a second pass.
template <bool Regular>
bool skin_range(const SkinLine* v, const SkinBone* bones, AliceDrawVertex* dst, size_t count) {
    // vmla rounds twice on the Cortex-A9, and the build forbids contraction
    // elsewhere: each one is the separate multiply and add of the old kernel.
    const auto bias = vdupq_n_f32(128.f), minus_one = vdupq_n_f32(-1.f);
    const auto unpack = vdup_n_f32(1.f / 127.5f);
    auto* out = reinterpret_cast<uint8_t*>(dst);
    constexpr size_t kStride = sizeof(AliceDrawVertex);
    const SkinLine* const end = v + count;
    auto short_normals = vdup_n_u32(0);
    while (v < end) {
        prefetch(v, 6);
        const size_t available = size_t(end - v);
        const size_t run = v->run < available ? v->run : available;
        if (Regular && run >= 4) {
            const size_t n = run & ~size_t(3);
            rigid_run(v, bones[v->bone[0]], out, n);
            v += n;
            out += n * kStride;
            continue;
        }
        const auto head = load_head(v);
        const auto xy = vget_low_f32(head), zw = vget_high_f32(head);
        const auto bind = vget_low_u16(vmovl_u8(vreinterpret_u8_f32(vdup_lane_f32(zw, 1))));
        const auto b = vmlaq_lane_f32(minus_one, vcvtq_f32_u32(vmovl_u16(bind)), unpack, 0);
        const auto bxy = vget_low_f32(b), bz = vget_high_f32(b);
        const unsigned influences = v->influences;
        float32x4_t position, normal = bias;
        uint16x4_t bytes;
        const auto check_normal = [&] {
            const auto d = vsubq_f32(normal, bias);
            const auto e = vmulq_f32(d, d);
            const auto length2 = vadd_f32(vpadd_f32(vget_low_f32(e), vget_low_f32(e)), vget_high_f32(e));
            // The absolute compare is one vector instruction. GCC takes vclt apart.
            const auto near_limit = vcagt_f32(vdup_n_f32(kShortNormal * 1.05f), length2);
            short_normals = vorr_u32(short_normals, near_limit);
        };
        if (influences == 1) {
            const auto c = transform(bones[v->bone[0]], xy, zw, bxy, bz);
            position = c.position;
            normal = vaddq_f32(bias, c.normal);
            if constexpr (!Regular) check_normal();
            bytes = vmovn_u32(vcvtq_u32_f32(normal));
        } else if (influences) {
            position = vdupq_n_f32(0.f);
            const auto add = [&](unsigned k) {
                const auto c = transform(bones[v->bone[k]], xy, zw, bxy, bz);
                const auto f = vld1_f32(&kFactors[v->weight[k]].position);
                position = vmlaq_lane_f32(position, c.position, f, 0);
                normal = vmlaq_lane_f32(normal, c.normal, f, 1);
            };
            add(0);
            add(1);
            if (influences > 2) {
                add(2);
                if (influences > 3) add(3);
            }
            check_normal();
            bytes = vmovn_u32(vcvtq_u32_f32(normal));
        } else {
            position = head;
            bytes = bind;
        }
        // x y | z uv | nx ny nz 0, 0
        const auto packed = vmovn_u16(vcombine_u16(bytes, vdup_n_u16(0)));
        const auto n8 = vand_u8(packed, vreinterpret_u8_u32(vdup_n_u32(0xffffffu)));
        const auto zuv = vtrn_u32(vreinterpret_u32_f32(vget_high_f32(position)), load_uv(v)).val[0];
        store(out, vreinterpret_u32_f32(vget_low_f32(position)), zuv);
        vst1_u8(out + 16, n8);
        ++v;
        out += kStride;
    }
    return vget_lane_u32(short_normals, 0);
}

// A short blend never changes a position or a UV. Recompute just the
// weighted normals that could be short, without reading the draw buffer.
void repair_normals(const SkinLine* v, const SkinBone* bones, AliceDrawVertex* dst, size_t count, bool regular) {
    for (size_t i = 0; i < count; ++i) {
        const auto& in = v[i];
        if (!in.influences || (regular && in.influences == 1)) continue;
        const auto zw = vget_high_f32(load_head(&in));
        const auto bind = vget_low_u16(vmovl_u8(vreinterpret_u8_f32(vdup_lane_f32(zw, 1))));
        const auto b = vaddq_f32(vmulq_n_f32(vcvtq_f32_u32(vmovl_u16(bind)), 1.f / 127.5f),
                                 vdupq_n_f32(-1.f));
        const auto xy = vget_low_f32(b), z = vget_high_f32(b);
        auto n = vdupq_n_f32(128.f);
        for (unsigned k = 0; k < in.influences; ++k) {
            const auto& m = bones[in.bone[k]].normal;
            auto r = vaddq_f32(vmulq_lane_f32(vld1q_f32(m[0]), xy, 0),
                               vmulq_lane_f32(vld1q_f32(m[1]), xy, 1));
            r = vaddq_f32(r, vmulq_lane_f32(vld1q_f32(m[2]), z, 0));
            n = vaddq_f32(n, vmulq_n_f32(r, kFactors[in.weight[k]].normal));
        }
        const auto d = vsubq_f32(n, vdupq_n_f32(128.f));
        pack_short_normal(dst + i, vgetq_lane_f32(d, 0), vgetq_lane_f32(d, 1), vgetq_lane_f32(d, 2));
    }
}

#else

inline float bind_component(uint8_t b) { return float(b) * (1.f / 127.5f) - 1.f; }

// The same operations one float at a time, for hosts without NEON.
void skin_range(const SkinLine* v, const SkinBone* bones, AliceDrawVertex* out, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        const auto& in = v[i];
        AliceDrawVertex d;
        d.u = in.u;
        d.v = in.v;
        if (!in.influences) {
            d.x = in.x, d.y = in.y, d.z = in.z;
            d.nx = in.normal[0], d.ny = in.normal[1], d.nz = in.normal[2];
            out[i] = d;
            continue;
        }
        const float at[3] = {in.x, in.y, in.z};
        const float bind[3] = {bind_component(in.normal[0]), bind_component(in.normal[1]),
                               bind_component(in.normal[2])};
        float p[3] = {0.f, 0.f, 0.f}, n[3] = {128.f, 128.f, 128.f};
        // The cooked stream guarantees a full weight for a rigid vertex.
        const auto blend = [&](unsigned k, Factor f) {
            const auto& b = bones[in.bone[k]];
            for (int c = 0; c < 3; ++c) {
                const float q = b.position[0][c] * at[0] + b.position[1][c] * at[1] +
                                b.position[2][c] * at[2] + b.position[3][c];
                const float r = b.normal[0][c] * bind[0] + b.normal[1][c] * bind[1] + b.normal[2][c] * bind[2];
                p[c] = p[c] + q * f.position;
                n[c] = n[c] + r * f.normal;
            }
        };
        if (in.influences == 1) blend(0, {1.f, 1.f});
        else {
            blend(0, kFactors[in.weight[0]]);
            blend(1, kFactors[in.weight[1]]);
            if (in.influences > 2) blend(2, kFactors[in.weight[2]]);
            if (in.influences > 3) blend(3, kFactors[in.weight[3]]);
        }
        d.x = p[0], d.y = p[1], d.z = p[2];
        d.nx = uint8_t(n[0]), d.ny = uint8_t(n[1]), d.nz = uint8_t(n[2]);
        pack_short_normal(&d, n[0] - 128.f, n[1] - 128.f, n[2] - 128.f);
        out[i] = d;
    }
}

#endif

}  // namespace

void SkinPalette::finish(const std::vector<uint8_t>* used) {
    const size_t count = used ? used->size() : bones.size();
    regular = !bones.empty();
    if (bones.empty()) return;
    // One uniform actor scale covers every bone, as in alice_normal_palette.
    const auto* first = bones[0].position[0];
    const float length = std::sqrt(first[0]*first[0] + first[1]*first[1] + first[2]*first[2]);
    const float scale = length > 1e-6f ? 127.5f / length : 127.5f;
    // The smallest eigenvalue of R'R is the square of the smallest stretch.
    // Gershgorin bounds it from below by each diagonal less its row.
    // A translation of -0 becomes +0: a transformed position is then never
    // -0, and the old kernel's addition to zero needs no instruction.
#if AMR_SKIN_LINES_NEON
    auto stretch = vdup_n_f32(kUnitStretch * 2.f);
    const auto dot = [](float32x4_t a, float32x4_t b) {
        const auto m = vmulq_f32(a, b);
        return vadd_f32(vpadd_f32(vget_low_f32(m), vget_low_f32(m)), vget_high_f32(m));
    };
    for (size_t i = 0; i < count; ++i) {
        auto& bone = bones[used ? (*used)[i] : i];
        // The fourth lane of a skin matrix column is zero, and stays zero.
        const auto x = vmulq_n_f32(vld1q_f32(bone.position[0]), scale);
        const auto y = vmulq_n_f32(vld1q_f32(bone.position[1]), scale);
        const auto z = vmulq_n_f32(vld1q_f32(bone.position[2]), scale);
        vst1q_f32(bone.normal[0], x);
        vst1q_f32(bone.normal[1], y);
        vst1q_f32(bone.normal[2], z);
        const auto xy = vabs_f32(dot(x, y)), xz = vabs_f32(dot(x, z)), yz = vabs_f32(dot(y, z));
        stretch = vmin_f32(stretch, vsub_f32(dot(x, x), vadd_f32(xy, xz)));
        stretch = vmin_f32(stretch, vsub_f32(dot(y, y), vadd_f32(xy, yz)));
        stretch = vmin_f32(stretch, vsub_f32(dot(z, z), vadd_f32(xz, yz)));
        vst1q_f32(bone.position[3], vaddq_f32(vld1q_f32(bone.position[3]), vdupq_n_f32(0.f)));
    }
    regular = vget_lane_f32(stretch, 0) >= kUnitStretch;
#else
    for (size_t i = 0; i < count; ++i) {
        auto& bone = bones[used ? (*used)[i] : i];
        for (int column = 0; column < 3; ++column)
            for (int row = 0; row < 4; ++row)
                bone.normal[column][row] = bone.position[column][row] * scale;
        for (float& t : bone.position[3]) t += 0.f;
        const auto dot = [&](int a, int b) {
            const auto *p = bone.normal[a], *q = bone.normal[b];
            return p[0]*q[0] + p[1]*q[1] + p[2]*q[2];
        };
        const float xy = std::fabs(dot(0, 1)), xz = std::fabs(dot(0, 2)), yz = std::fabs(dot(1, 2));
        regular = regular && dot(0, 0) - (xy + xz) >= kUnitStretch &&
                  dot(1, 1) - (xy + yz) >= kUnitStretch && dot(2, 2) - (xz + yz) >= kUnitStretch;
    }
#endif
}

void skin_lines_range(const AliceMesh& mesh, const SkinPalette& palette, AliceDrawVertex* out,
                      size_t begin, size_t end) {
    if (begin >= end) return;
    const auto* lines = mesh.lines.data() + begin;
    const auto* bones = palette.bones.data();
    const size_t count = end - begin;
#if AMR_SKIN_LINES_NEON
    const bool regular = palette.regular && mesh.unit_normals;
    const bool repair = regular ? skin_range<true>(lines, bones, out + begin, count)
                                : skin_range<false>(lines, bones, out + begin, count);
    if (repair) repair_normals(lines, bones, out + begin, count, regular);
#else
    skin_range(lines, bones, out + begin, count);
#endif
}

}  // namespace amr::vita
