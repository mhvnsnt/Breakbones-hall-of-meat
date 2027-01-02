// Four component matrix-column arithmetic. No reciprocal estimate or FMA:
// keep the scalar oracle's rounding/order on Cortex-A9 and host alike.
#pragma once
#if !defined(AMR_NEON_PORTABLE) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
#include <arm_neon.h>
#else
// Portable intrinsics subset for non-ARM oracle builds.
struct float32x4_t { float v[4]; };
inline float32x4_t vld1q_f32(const float* p) { return {{p[0],p[1],p[2],p[3]}}; }
inline void vst1q_f32(float* p, float32x4_t a) { for(int i=0;i<4;++i) p[i]=a.v[i]; }
inline float32x4_t vdupq_n_f32(float x) { return {{x,x,x,x}}; }
inline float32x4_t vaddq_f32(float32x4_t a,float32x4_t b) {
    for(int i=0;i<4;++i) a.v[i]+=b.v[i]; return a;
}
inline float32x4_t vmulq_n_f32(float32x4_t a,float b) {
    for(int i=0;i<4;++i) a.v[i]*=b; return a;
}
#endif
#include "vita/alice_file.h"
namespace amr { namespace vita {
inline float32x4_t skin_transform4(const Mat4& m, const Vec3& p) {
    auto r = vaddq_f32(vmulq_n_f32(vld1q_f32(m.m), p.x),
                       vmulq_n_f32(vld1q_f32(m.m+4), p.y));
    r = vaddq_f32(r, vmulq_n_f32(vld1q_f32(m.m+8), p.z));
    return vaddq_f32(r, vld1q_f32(m.m+12));
}
inline Vec3 skin_position_neon(const PackedSkinVertex& v, const std::vector<Mat4>& palette) {
    if (!v.total) return v.pos;
    auto r = vdupq_n_f32(0);
    unsigned left = v.total;
    for (int k=0;k<4 && left;++k) {
        left -= v.weight[k];
        if (!v.weight[k] || v.bone[k]>=palette.size()) continue;
        r = vaddq_f32(r, vmulq_n_f32(skin_transform4(palette[v.bone[k]],v.pos), v.factor[k]));
    }
    float p[4]; vst1q_f32(p,r); return {p[0],p[1],p[2]};
}
inline void skin_normal_neon(const PackedSkinVertex& v, const uint8_t* bind,
                             const float* rot, size_t bones, AliceDrawVertex* d) {
    if(!v.total) { d->nx=bind[0]; d->ny=bind[1]; d->nz=bind[2]; return; }
    const float bx=float(bind[0])*(1.0f/127.5f)-1.0f;
    const float by=float(bind[1])*(1.0f/127.5f)-1.0f;
    const float bz=float(bind[2])*(1.0f/127.5f)-1.0f;
    auto r=vdupq_n_f32(128);
    unsigned left = v.total;
    for(int k=0;k<4 && left;++k) {
        left -= v.weight[k];
        if(!v.weight[k] || v.bone[k]>=bones) continue;
        const float* m=rot+v.bone[k]*9;
        // The fourth lane is discarded. Overlap the next column, and
        // duplicate the final float to stay inside the last nine-float bone.
#if !defined(AMR_NEON_PORTABLE) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
        const auto z = vcombine_f32(vld1_f32(m+6), vld1_dup_f32(m+8));
#else
        const float32x4_t z{{m[6],m[7],m[8],m[8]}};
#endif
        auto q=vaddq_f32(vmulq_n_f32(vld1q_f32(m),bx),vmulq_n_f32(vld1q_f32(m+3),by));
        q=vaddq_f32(q,vmulq_n_f32(z,bz));
        if(v.weight[k]!=v.total) q=vmulq_n_f32(q,kWeights.weight[v.weight[k]]*kWeights.recip[v.total]);
        r=vaddq_f32(r,q);
    }
    float n[4]; vst1q_f32(n,r);
    const float x=n[0]-128,y=n[1]-128,z=n[2]-128;
    if(x*x+y*y+z*z < kShortNormal)
        alice_pack_normal(x,y,z,&d->nx,&d->ny,&d->nz);
    else { d->nx=uint8_t(n[0]); d->ny=uint8_t(n[1]); d->nz=uint8_t(n[2]); }
}
} }
