#include "pc_placement.h"

#include <cmath>

#include "detmath.h"
#include "ue_math.h"

namespace amr {
namespace {

struct Turn {
    float sp, sy, sr, cp, cy, cr;
    explicit Turn(const Rot3& r) {
        const UeMath& m = UeMath::get();
        sp = m.sin_u(r.pitch), sy = m.sin_u(r.yaw), sr = m.sin_u(r.roll);
        cp = m.cos_u(r.pitch), cy = m.cos_u(r.yaw), cr = m.cos_u(r.roll);
    }
};

// FVector::SafeNormal.
Vec3 unit(const Vec3& v, float q) {
    if (q == 1.f) return v;
    if (1.e-8f > q) return {0, 0, 0};
    const float by = detmath::refined_inverse_sqrt(q);
    return {v.x * by, v.y * by, v.z * by};
}

// rcpss of a Ryzen 5800X, then one step of Newton: d3dx10_35.dll, RVA 5843f. In each group of 16 the low nibble selects a
// shared linear correction. The estimates count 1/8192 for inputs in [1,2).
float reciprocal(float det) {
    struct Band { uint8_t slope, bias; uint16_t base[16]; };
    static constexpr Band bands[] = {
        {120, 15, {8190,8158,8127,8095,8065,8034,8003,7973,7943,7913,7883,7854,7825,7796,7767,7738}},
        {108,  3, {7708,7680,7652,7625,7597,7570,7543,7516,7489,7462,7436,7410,7384,7358,7332,7307}},
        { 95,  3, {7280,7255,7230,7205,7181,7156,7132,7108,7084,7060,7037,7013,6990,6967,6944,6921}},
        { 86, 11, {6897,6875,6852,6830,6808,6786,6764,6742,6721,6699,6678,6657,6636,6615,6594,6574}},
        { 78,  7, {6552,6532,6512,6492,6472,6452,6432,6413,6393,6374,6354,6335,6316,6297,6278,6260}},
        { 71, 49, {6241,6223,6204,6186,6168,6150,6132,6114,6096,6079,6061,6044,6026,6009,5992,5975}},
        { 68,  3, {5957,5940,5924,5907,5890,5874,5858,5841,5825,5809,5793,5777,5761,5746,5730,5714}},
        { 63,  5, {5698,5683,5667,5652,5637,5622,5607,5592,5577,5562,5548,5533,5519,5504,5490,5475}},
        { 55, 25, {5461,5447,5432,5418,5405,5391,5377,5363,5350,5336,5322,5309,5296,5282,5269,5256}},
        { 52, 15, {5242,5229,5216,5203,5191,5178,5165,5152,5140,5127,5115,5102,5090,5078,5065,5053}},
        { 47, 37, {5041,5029,5017,5005,4993,4981,4969,4958,4946,4934,4923,4911,4900,4888,4877,4866}},
        { 44, 23, {4854,4843,4832,4821,4810,4799,4788,4777,4766,4755,4744,4734,4723,4713,4702,4691}},
        { 40, 15, {4680,4670,4660,4649,4639,4629,4619,4609,4598,4588,4578,4568,4559,4549,4539,4529}},
        { 39, 18, {4519,4510,4500,4490,4481,4471,4462,4452,4443,4433,4424,4415,4406,4396,4387,4378}},
        { 36,  3, {4368,4359,4350,4341,4332,4323,4315,4306,4297,4288,4279,4271,4262,4253,4245,4236}},
        { 36,  7, {4228,4219,4211,4202,4194,4186,4177,4169,4161,4153,4144,4136,4128,4120,4112,4104}},
    };
    int exp = 0;
    const float mantissa = std::frexp(std::fabs(det), &exp);
    const int bin = int(mantissa * 8192.f) - 4096;
    const Band& band = bands[bin >> 8];
    const int estimate = band.base[(bin >> 4) & 15] - ((band.slope * (bin & 15) + band.bias) >> 6);
    const float seed = std::copysign(std::ldexp(float(estimate), -12 - exp), det);
    return (seed + seed) - det * (seed * seed);
}

}  // namespace

PcMatrix pc_actor_matrix(const Vec3& at, const Rot3& rotation, float draw_scale, const Vec3& draw_scale3d, const Vec3& pivot) {
    const Turn t(rotation);
    const float sx = draw_scale3d.x * draw_scale, sy = draw_scale3d.y * draw_scale, sz = draw_scale3d.z * draw_scale;
    const float a = sx * pivot.x, b = sy * pivot.y, c = sz * pivot.z;
    const float side = b * t.cr + c * t.sr;
    PcMatrix out{{
        {sx * t.cy * t.cp, sx * t.cp * t.sy, sx * t.sp, 0.f},
        {(t.cy * t.sp * t.sr - t.cr * t.sy) * sy, (t.sy * t.sp * t.sr + t.cy * t.cr) * sy, -(sy * t.cp * t.sr), 0.f},
        {-((t.cy * t.cr * t.sp + t.sy * t.sr) * sz), (t.cy * t.sr - t.cr * t.sy * t.sp) * sz, sz * t.cp * t.cr, 0.f},
        {0.f, 0.f, 0.f, 1.f},
    }};
    out.m[3][0] = ((at.x - a * t.cy * t.cp) + c * t.cy * t.cr * t.sp) - b * t.cy * t.sp * t.sr + side * t.sy;
    out.m[3][1] = at.y - (((a * t.cp * t.sy + side * t.cy) - c * t.cr * t.sy * t.sp) + b * t.sy * t.sp * t.sr);
    out.m[3][2] = at.z - ((c * t.cp * t.cr + a * t.sp) - b * t.cp * t.sr);
    return out;
}

PcMatrix pc_scale_rotation_translation(const Vec3& s, const Rot3& rotation, const Vec3& at) {
    const Turn t(rotation);
    return {{
        {t.cy * t.cp * s.x, t.cp * t.sy * s.x, s.x * t.sp, 0.f},
        {(t.cy * t.sp * t.sr - t.cr * t.sy) * s.y, (t.sy * t.sp * t.sr + t.cy * t.cr) * s.y, -(t.cp * t.sr) * s.y, 0.f},
        {-(t.cy * t.cr * t.sp + t.sy * t.sr) * s.z, (t.cy * t.sr - t.cr * t.sy * t.sp) * s.z, t.cp * t.cr * s.z, 0.f},
        {at.x, at.y, at.z, 1.f},
    }};
}

PcMatrix pc_product(const PcMatrix& a, const PcMatrix& b) {
    PcMatrix out;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            out.m[i][j] = ((a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j]) + a.m[i][2] * b.m[2][j]) + a.m[i][3] * b.m[3][j];
    return out;
}

bool pc_inverse(const PcMatrix& in, PcMatrix* out) {
    // The order of D3DX for the six products of each cofactor. The other rows of a lane are its neighbours across the two
    // shuffle bits.
    const auto& m = in.m;
    float adj[4][4];
    for (int i = 0; i < 4; ++i) {
        const auto &b = m[i ^ 1], &c = m[i ^ 2], &d = m[i ^ 3];
        adj[0][i] = c[1] * (b[3] * d[2]) - c[1] * (d[3] * b[2]) + c[3] * (d[1] * b[2]) - c[3] * (b[1] * d[2])
                  + c[2] * (b[1] * d[3]) - c[2] * (d[1] * b[3]);
        adj[1][i] = c[0] * (d[3] * b[2]) - c[0] * (b[3] * d[2]) - c[2] * (d[3] * b[0]) + c[2] * (b[3] * d[0])
                  + c[3] * (b[0] * d[2]) - c[3] * (d[0] * b[2]);
        const float minor = c[0] * (b[1] * d[3]) - c[0] * (d[1] * b[3]);
        adj[2][i] = c[3] * (b[1] * d[0]) - (c[3] * (d[1] * b[0]) + minor) + c[1] * (d[3] * b[0]) - c[1] * (b[3] * d[0]);
        const float minor_z = c[0] * (d[1] * b[2]) - c[0] * (b[1] * d[2]);
        adj[3][i] = c[2] * (d[1] * b[0]) - minor_z - c[2] * (b[1] * d[0]) - c[1] * (b[0] * d[2]) + c[1] * (d[0] * b[2]);
    }
    const float det = (m[1][0] * adj[0][1] + m[3][0] * adj[0][3]) + (m[0][0] * adj[0][0] + m[2][0] * adj[0][2]);
    if (det == 0.f || !std::isfinite(det)) return false;
    const float by = reciprocal(det);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out->m[i][j] = adj[i][j] * by;
    return true;
}

PcMatrix pc_component_matrix(const PcMatrix& parent, const PcRelative& r) {
    PcMatrix p = parent;
    if (r.absolute.translation) p.m[3][0] = p.m[3][1] = p.m[3][2] = 0.f;
    if (r.absolute.rotation || r.absolute.scale) {
        for (int j = 0; j < 3; ++j) {  // The PC takes the columns, not the axes.
            Vec3 v{p.m[0][j], p.m[1][j], p.m[2][j]};
            if (r.absolute.scale) {
                const float q = (v.x * v.x + v.y * v.y) + v.z * v.z;
                if (q > 1.e-8f) {
                    const float by = detmath::refined_inverse_sqrt(q);
                    v = {v.x * by, v.y * by, v.z * by};
                }
            }
            if (r.absolute.rotation) {
                const float length = float(std::sqrt((double(v.z) * v.z + double(v.y) * v.y) + double(v.x) * v.x));
                v = {j == 0 ? length : 0.f, j == 1 ? length : 0.f, j == 2 ? length : 0.f};
            }
            p.m[0][j] = v.x, p.m[1][j] = v.y, p.m[2][j] = v.z;
        }
    }
    const Vec3 scale{r.scale3d.x * r.scale, r.scale3d.y * r.scale, r.scale3d.z * r.scale};
    return pc_product(pc_scale_rotation_translation(scale, r.rotation, r.translation), p);
}

PcHullSpace::PcHullSpace(const PcMatrix& component, const Vec3& scale) : scale(scale) {
    const float s[3] = {scale.x, scale.y, scale.z};
    PcMatrix whole = component;
    const bool nothing = std::fabs(s[0]) < 1.e-4f && std::fabs(s[1]) < 1.e-4f && std::fabs(s[2]) < 1.e-4f;
    if (nothing) whole = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};
    for (int i = 0; i < 3 && !nothing; ++i) {
        const float out = 1.f / s[i];
        for (int j = 0; j < 3; ++j) whole.m[i][j] *= out;
    }
    for (int i = 0; i < 4; ++i) turned[i] = {whole.m[i][0], whole.m[i][1], whole.m[i][2]};
    whole = pc_product({{{s[0], 0, 0, 0}, {0, s[1], 0, 0}, {0, 0, s[2], 0}, {0, 0, 0, 1}}}, whole);
    PcMatrix back;
    if (!pc_inverse(whole, &back)) return;
    valid = true;
    for (int i = 0; i < 3; ++i) axes[i] = {back.m[i][0], back.m[i][1], back.m[i][2]};
    origin = {back.m[3][0], back.m[3][1], back.m[3][2]};
    const auto& m = whole.m;  // 0x005a5490
    for (int i = 0; i < 4; ++i) forth[i] = {m[i][0], m[i][1], m[i][2]};
    normal[0] = {m[1][1] * m[2][2] - m[1][2] * m[2][1], m[2][0] * m[1][2] - m[1][0] * m[2][2], m[1][0] * m[2][1] - m[2][0] * m[1][1]};
    normal[1] = {m[0][2] * m[2][1] - m[0][1] * m[2][2], m[0][0] * m[2][2] - m[0][2] * m[2][0], m[0][1] * m[2][0] - m[0][0] * m[2][1]};
    normal[2] = {m[0][1] * m[1][2] - m[0][2] * m[1][1], m[0][2] * m[1][0] - m[0][0] * m[1][2], m[0][0] * m[1][1] - m[0][1] * m[1][0]};
    mirrored = 0.f > ((m[2][2] * m[1][1] - m[2][1] * m[1][2]) * m[0][0] - (m[2][2] * m[0][1] - m[2][1] * m[0][2]) * m[1][0]) +
                         (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * m[2][0];
}

Vec3 PcHullSpace::local(const Vec3& p) const {
    return {((p.x * axes[0].x + p.z * axes[2].x) + p.y * axes[1].x) + origin.x,
            ((p.z * axes[2].y + p.y * axes[1].y) + p.x * axes[0].y) + origin.y,
            ((p.z * axes[2].z + p.y * axes[1].z) + p.x * axes[0].z) + origin.z};
}

Vec3 PcHullSpace::local_to_faces(const Vec3& p) const {
    Vec3 out = local(p);
    out.x = ((p.y * axes[1].x + p.z * axes[2].x) + p.x * axes[0].x) + origin.x;
    return out;
}

Vec3 PcHullSpace::reach(const Vec3& half) const {  // 0x00dba0a6..0x00dba108, 0x0116ec80
    const float side[3] = {half.x, half.y, half.z};
    float out[3];
    for (int k = 0; k < 3; ++k) {
        const auto at = [&](int corner) {
            const auto of = [&](int i) { return (corner >> i & 1 ? side[i] : -side[i]) * axes[i].component(k); };
            return ((of(1) + of(0)) + of(2)) + origin.component(k);
        };
        float low = at(0), high = low;
        for (int corner = 1; corner < 8; ++corner) low = std::fmin(low, at(corner)), high = std::fmax(high, at(corner));
        out[k] = (high - low) * .5f;
    }
    return {out[0], out[1], out[2]};
}

Vec3 PcHullSpace::world(const Vec3& p) const {
    return {((p.x * forth[0].x + p.y * forth[1].x) + p.z * forth[2].x) + forth[3].x,
            ((p.z * forth[2].y + p.y * forth[1].y) + p.x * forth[0].y) + forth[3].y,
            ((p.z * forth[2].z + p.y * forth[1].z) + p.x * forth[0].z) + forth[3].z};
}

Vec3 PcHullSpace::world_normal(const Vec3& n) const {
    Vec3 v{((n.z * normal[2].x + n.y * normal[1].x) + n.x * normal[0].x) + 0.f,
           ((n.z * normal[2].y + n.y * normal[1].y) + n.x * normal[0].y) + 0.f,
           ((n.z * normal[2].z + n.y * normal[1].z) + n.x * normal[0].z) + 0.f};
    if (mirrored) v = {-v.x, -v.y, -v.z};
    return unit(v, (v.x * v.x + v.y * v.y) + v.z * v.z);
}

BoxElement PcHullSpace::element(const Vec3* tm, const Vec3& size) const {  // 0x00dd4788..0x00dd492f
    BoxElement out;
    const auto& m = turned;
    for (int i = 0; i < 4; ++i) {
        const Vec3 a = i < 3 ? tm[i] : Vec3{tm[3].x * scale.x, tm[3].y * scale.y, tm[3].z * scale.z};
        const float w = i < 3 ? 0.f : 1.f;
        out.turn[i] = {((a.x * m[0].x + a.y * m[1].x) + a.z * m[2].x) + w * m[3].x, ((a.x * m[0].y + a.y * m[1].y) + a.z * m[2].y) + w * m[3].y,
                       ((a.x * m[0].z + a.y * m[1].z) + a.z * m[2].z) + w * m[3].z};
    }
    const float by = scale.x * .5f;
    out.half = {by * size.x, by * size.y, by * size.z};
    return out;
}

}  // namespace amr
