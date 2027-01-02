#pragma once

#include <algorithm>
#include <array>
#include <cstring>

#include "vita/skin_neon.h"

namespace amr::vita::me_skin {

// Shared by both levels for the player's two meshes and visible actors.
inline void normal_palette(const std::vector<Mat4>& palette, std::vector<float>& normals,
                           const std::vector<uint8_t>* used = nullptr) {
    normals.reserve(palette.size() * 9 + 1);
    alice_normal_palette(palette, &normals, used);
    normals.push_back(0.f);  // Last vector load also reads one padding lane.
}

struct Segment {
    const AliceMesh* mesh;
    const std::vector<Mat4>* palette;
    const std::vector<float>* normals;
    AliceDrawVertex* out;
    size_t count;
};

// Copy exactly the fields the skinner owns (position, UV, normal bytes).
inline void copy_skinned(const AliceDrawVertex* src, AliceDrawVertex* dst, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        std::memcpy(static_cast<void*>(dst + i), src + i, 16);
        std::memcpy(&dst[i].nx, &src[i].nx, 3);
    }
}

// Only 256 input values are possible for a packed bind-normal channel.
inline constexpr auto kBindComponents = [] {
    std::array<float, 256> values{};
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = float(i) * (1.f / 127.5f) - 1.f;
    return values;
}();

// Load each influence once for both the position and the packed normal.
// Unlike a general skin job, these VSK streams always update both. The
// extra float at the end of the nine-float palette keeps the final vector
// load in bounds. Its fourth lane is never used.
inline void skin_range(const Segment& s, size_t lo, size_t hi) {
    const auto& mesh = *s.mesh;
    const auto& palette = *s.palette;
    const auto& rot = *s.normals;
    if (skin_impl() != SkinImpl::Neon || mesh.skin_stream.size() != s.count ||
        mesh.bones.size() != palette.size() || mesh.bind_normals.size() < s.count * 4 ||
        rot.size() != palette.size() * 9 + 1) {
        alice_skin_vertices_range(mesh, palette, rot, s.out, lo, hi);
        return;
    }
    constexpr size_t kBlock = 64;
    AliceDrawVertex block[kBlock];
    for (size_t base = lo; base < hi; base += kBlock) {
        const size_t count = std::min(kBlock, hi - base);
        for (size_t j = 0; j < count; ++j) {
            const size_t i = base + j;
            const auto& v = mesh.skin_stream[i];
            const uint8_t* bind = mesh.bind_normals.data() + 4 * i;
            auto& out = block[j];
            out.u = v.u;
            out.v = v.v;
            if (!v.total) {
                out.x = v.pos.x; out.y = v.pos.y; out.z = v.pos.z;
                std::memcpy(&out.nx, bind, 3);
                continue;
            }
            const float bx = kBindComponents[bind[0]];
            const float by = kBindComponents[bind[1]];
            const float bz = kBindComponents[bind[2]];
            auto position = vdupq_n_f32(0.f);
            auto normal = vdupq_n_f32(128.f);
            int left = v.total;
            for (int k = 0; k < 4 && left; ++k) {
                const unsigned weight = v.weight[k];
                if (!weight) continue;
                left -= weight;
                const size_t bone = v.bone[k];  // validated by load_alice_mesh
                const float* m = rot.data() + 9 * bone;
                const auto point = skin_transform4(palette[bone], v.pos);
                auto n = vaddq_f32(vmulq_n_f32(vld1q_f32(m), bx), vmulq_n_f32(vld1q_f32(m + 3), by));
                n = vaddq_f32(n, vmulq_n_f32(vld1q_f32(m + 6), bz));
                if (weight != v.total)
                    n = vmulq_n_f32(n, kWeights.weight[weight] * kWeights.recip[v.total]);
                position = vaddq_f32(position, vmulq_n_f32(point, v.factor[k]));
                normal = vaddq_f32(normal, n);
            }
            float xyz[4], n[4];
            vst1q_f32(xyz, position);
            vst1q_f32(n, normal);
            out.x = xyz[0]; out.y = xyz[1]; out.z = xyz[2];
            const float x = n[0] - 128.f, y = n[1] - 128.f, z = n[2] - 128.f;
            if (x*x + y*y + z*z < kShortNormal) {
                alice_pack_normal(x, y, z, &out.nx, &out.ny, &out.nz);
            } else {
                out.nx = uint8_t(n[0]);
                out.ny = uint8_t(n[1]);
                out.nz = uint8_t(n[2]);
            }
        }
        // Write the uncached GXM stream sequentially. Preserve UV2 and the reserved byte.
        copy_skinned(block, s.out + base, count);
    }
}

// VSK validates every nonzero influence at load time. The padded normal
// palette allows the fourth lane to overlap the following column.
inline float32x4_t rotate_normal(const float* m, float x, float y, float z) {
    auto n = vaddq_f32(vmulq_n_f32(vld1q_f32(m), x), vmulq_n_f32(vld1q_f32(m + 3), y));
    return vaddq_f32(n, vmulq_n_f32(vld1q_f32(m + 6), z));
}

// The kernel of SkinLayout::Split. skin_kernel.cpp must give the same bytes.
// Keep the output write-only. In particular, skin directly into the NPC
// cache so it is still hot when the same lane uploads the chunk.
inline void skin_split_range(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                             const std::vector<float>& rot, AliceDrawVertex* dst, size_t begin, size_t end) {
    const size_t count = mesh.vertices.size();
    if (skin_impl() != SkinImpl::Neon || mesh.skin_stream.size() != count ||
        mesh.bones.size() != palette.size() || mesh.bind_normals.size() < count * 4 ||
        rot.size() != palette.size() * 9 + 1) {
        alice_skin_vertices_range(mesh, palette, rot, dst, begin, end);
        return;
    }
    for (size_t i = begin; i < end; ++i) {
        const auto& v = mesh.skin_stream[i];
        const auto* bind = mesh.bind_normals.data() + 4 * i;
        auto& out = dst[i];
        const float bx = kBindComponents[bind[0]];
        const float by = kBindComponents[bind[1]];
        const float bz = kBindComponents[bind[2]];
        auto position = vdupq_n_f32(0.f);
        auto normal = vdupq_n_f32(128.f);
        if (v.weight[0] == 255 && v.total == 255) {
            // All Colt vertices and about half the patrol vertices. Both
            // factors are exactly one. Keep the initial add for signed zero.
            const auto bone = v.bone[0];
            position = vaddq_f32(position, skin_transform4(palette[bone], v.pos));
            normal = vaddq_f32(normal, rotate_normal(rot.data() + 9 * bone, bx, by, bz));
        } else if (v.total) {
            int left = v.total;
#if defined(__GNUC__) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
            // Unrolling all four matrix pairs spills NEON registers to the
            // stack on Cortex-A9. Only two are needed for most blends.
#pragma GCC unroll 1
#endif
            for (int k = 0; k < 4 && left; ++k) {
                const auto weight = v.weight[k];
                if (!weight) continue;
                left -= weight;
                const auto bone = v.bone[k];
                const auto p = skin_transform4(palette[bone], v.pos);
                auto n = rotate_normal(rot.data() + 9 * bone, bx, by, bz);
                // Position and normal factors round differently.
                if (weight != v.total)
                    n = vmulq_n_f32(n, kWeights.weight[weight] * kWeights.recip[v.total]);
                position = vaddq_f32(position, vmulq_n_f32(p, v.factor[k]));
                normal = vaddq_f32(normal, n);
            }
        } else {
            out.x = v.pos.x; out.y = v.pos.y; out.z = v.pos.z;
            out.u = v.u; out.v = v.v;
            std::memcpy(&out.nx, bind, 3);
            continue;
        }
#if !defined(AMR_NEON_PORTABLE) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
        // Pack the first 16 bytes into one write to the uncached ring.
        // UVs are raw half bits. Leave reserved and the second UV untouched.
        const uint32_t uv = v.u | (uint32_t(v.v) << 16);
        auto head = vsetq_lane_u32(uv, vreinterpretq_u32_f32(position), 3);
        std::memcpy(static_cast<void*>(&out), &head, sizeof head);
        const float x = vgetq_lane_f32(normal, 0) - 128.f;
        const float y = vgetq_lane_f32(normal, 1) - 128.f;
        const float z = vgetq_lane_f32(normal, 2) - 128.f;
#else
        float xyz[4], n[4];
        vst1q_f32(xyz, position);
        vst1q_f32(n, normal);
        out.x = xyz[0]; out.y = xyz[1]; out.z = xyz[2];
        out.u = v.u; out.v = v.v;
        const float x = n[0] - 128.f, y = n[1] - 128.f, z = n[2] - 128.f;
#endif
        if (x*x + y*y + z*z < kShortNormal) {
            alice_pack_normal(x, y, z, &out.nx, &out.ny, &out.nz);
        } else {
#if !defined(AMR_NEON_PORTABLE) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
            const auto bytes = vmovn_u32(vcvtq_u32_f32(normal));
            out.nx = uint8_t(vget_lane_u16(bytes, 0));
            out.ny = uint8_t(vget_lane_u16(bytes, 1));
            out.nz = uint8_t(vget_lane_u16(bytes, 2));
#else
            out.nx = uint8_t(n[0]); out.ny = uint8_t(n[1]); out.nz = uint8_t(n[2]);
#endif
        }
    }
}

}  // namespace amr::vita::me_skin
