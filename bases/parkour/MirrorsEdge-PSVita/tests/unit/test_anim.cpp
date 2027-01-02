// Unit tests for the skeletal animation decoders, the mesh vertex layout, the
// quaternion/skinning math and the Vita quantisation round trip.
#include <random>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "core/anim.h"
#include "core/mesh.h"
#include "core/skelmesh.h"
#include "test.h"

using namespace amr;

namespace {

bool near(float a, float b, float tol = 1e-4f) { return std::fabs(a - b) <= tol; }

void put_be16(std::vector<uint8_t>* v, uint16_t x) {
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x));
}
void put_be32(std::vector<uint8_t>* v, uint32_t x) {
    v->push_back(uint8_t(x >> 24));
    v->push_back(uint8_t(x >> 16));
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x));
}
void put_f32(std::vector<uint8_t>* v, float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    put_be32(v, x);
}
void put_half(std::vector<uint8_t>* v, float f) { put_be16(v, float_to_half(f)); }
void put_name(std::vector<uint8_t>* v, uint32_t index, int32_t number = 0) {
    put_be32(v, index);
    put_be32(v, uint32_t(number));
}
uint32_t pack_gpu_position(float x, float y, float z, const Vec3& origin, const Vec3& range) {
    auto enc = [](float v, float lo, float r, float div) -> uint32_t {
        if (r < 1e-9f) return 0;
        return uint32_t(std::lround((v - lo) / r * div));
    };
    const uint32_t xi = enc(x, origin.x, range.x, 1023) & 0x7FFu;
    const uint32_t yi = enc(y, origin.y, range.y, 1023) & 0x7FFu;
    const uint32_t zi = enc(z, origin.z, range.z, 511) & 0x3FFu;
    return xi | (yi << 11) | (zi << 22);
}

}  // namespace

// --- key decoders -----------------------------------------------------------
TEST(anim_quat_float96) {
    // A 90-degree rotation about Z: (0, 0, sin45, cos45).
    const Quat q = decode_quat_float96no(0.0f, 0.0f, 0.70710678f);
    CHECK_NEAR(q.x, 0.0f, 1e-5f);
    CHECK_NEAR(q.y, 0.0f, 1e-5f);
    CHECK_NEAR(q.z, 0.70710678f, 1e-5f);
    CHECK_NEAR(q.w, 0.70710678f, 1e-5f);
    const Vec3 p = quat_rotate(q, Vec3{1, 0, 0});
    CHECK_NEAR(p.x, 0.0f, 1e-5f);
    CHECK_NEAR(p.y, 1.0f, 1e-5f);
    CHECK_NEAR(p.z, 0.0f, 1e-5f);
    // Out-of-range components clamp W to zero rather than producing NaN.
    const Quat bad = decode_quat_float96no(1.0f, 1.0f, 1.0f);
    CHECK(std::isfinite(bad.w));
    CHECK_NEAR(bad.w, 0.0f, 1e-6f);
}

TEST(anim_quat_fixed48) {
    // 0.5 maps to (0.5 + 1) * 32767 = 49150 (UE Viewer's fixed-48 rule).
    const uint16_t half = uint16_t(std::lround((0.5f + 1.0f) * 32767.0f));
    const uint16_t zero = 32767;
    const uint16_t nin = uint16_t(std::lround((-0.5f + 1.0f) * 32767.0f));
    const Quat q = decode_quat_fixed48no(zero, half, nin);
    CHECK_NEAR(q.x, 0.0f, 1e-4f);
    CHECK_NEAR(q.y, 0.5f, 1e-4f);
    CHECK_NEAR(q.z, -0.5f, 1e-4f);
    CHECK_NEAR(q.w, std::sqrt(0.5f), 1e-4f);
}

TEST(anim_quat_fixed32) {
    // X:11, Y:11, Z:10 in the high/middle/low bits; 0.5 -> (0.5+1)*1023.
    const uint32_t x = uint32_t(std::lround(1.5f * 1023.0f));
    const uint32_t y = 1023;  // 0
    const uint32_t z = uint32_t(std::lround(1.25f * 511.0f));
    const Quat q = decode_quat_fixed32no((x << 21) | (y << 10) | z);
    CHECK_NEAR(q.x, 0.5f, 1e-3f);
    CHECK_NEAR(q.y, 0.0f, 1e-4f);
    CHECK_NEAR(q.z, 639.0f / 511.0f - 1.0f, 1e-5f);
    CHECK_NEAR(q.w, std::sqrt(1.0f - q.x * q.x - q.z * q.z), 1e-4f);
}

TEST(anim_quat_interval_fixed32) {
    // Values at the middle of each range decode to 0.
    const Quat q = decode_quat_interval_fixed32no((1023u << 21) | (1023u << 10) | 511u,
                                                  Vec3{0, 0, 0}, Vec3{1, 1, 1});
    CHECK_NEAR(q.x, 0.0f, 1e-4f);
    CHECK_NEAR(q.y, 0.0f, 1e-4f);
    CHECK_NEAR(q.z, 0.0f, 1e-4f);
    CHECK_NEAR(q.w, 1.0f, 1e-4f);
}

TEST(anim_quat_float32no) {
    const Quat q = decode_quat_float32no(0);
    CHECK(std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z));
    CHECK_NEAR(std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w), 1.0f, 1e-3f);
}

TEST(anim_vec_decoders) {
    uint8_t b[12];
    auto wr = [&](uint32_t at, float f) {
        uint32_t x;
        std::memcpy(&x, &f, 4);
        b[at] = uint8_t(x >> 24);
        b[at + 1] = uint8_t(x >> 16);
        b[at + 2] = uint8_t(x >> 8);
        b[at + 3] = uint8_t(x);
    };
    wr(0, 1.0f);
    wr(4, -2.0f);
    wr(8, 3.5f);
    const Vec3 v = decode_vec_float96(b);
    CHECK_NEAR(v.x, 1.0f, 1e-6f);
    CHECK_NEAR(v.y, -2.0f, 1e-6f);
    CHECK_NEAR(v.z, 3.5f, 1e-6f);

    // Fixed 48 covers -128..128.
    uint8_t f48[6];
    const uint16_t mid = 32767;
    const uint16_t quarter = uint16_t(32767 + 32767 / 4);
    f48[0] = uint8_t(mid >> 8); f48[1] = uint8_t(mid);
    f48[2] = uint8_t(quarter >> 8); f48[3] = uint8_t(quarter);
    f48[4] = uint8_t(mid >> 8); f48[5] = uint8_t(mid);
    const Vec3 fv = decode_vec_fixed48(f48);
    CHECK_NEAR(fv.x, 0.0f, 1e-3f);
    CHECK_NEAR(fv.y, 32.0f, 1e-2f);
    CHECK_NEAR(fv.z, 0.0f, 1e-3f);

    // Interval fixed 32: X:10, Y:11, Z:11, unsigned -1..1 scaled by range.
    const uint32_t bits = (511u) | (1023u << 10) | (1023u << 21);
    const Vec3 iv = decode_vec_interval_fixed32(bits, Vec3{10, 20, 30}, Vec3{4, 6, 8});
    CHECK_NEAR(iv.x, 10.0f, 1e-4f);
    CHECK_NEAR(iv.y, 20.0f, 1e-4f);
    CHECK_NEAR(iv.z, 30.0f, 1e-4f);
}

// --- quaternion interpolation ----------------------------------------------
TEST(anim_slerp) {
    const Quat a = decode_quat_float96no(0.0f, 0.0f, 0.0f);                 // identity
    const Quat b = decode_quat_float96no(0.0f, 0.0f, 0.70710678f);         // 90 deg Z
    const Quat half = quat_slerp(a, b, 0.5f);
    CHECK_NEAR(half.z, std::sin(3.14159265f / 8.0f), 1e-5f);
    CHECK_NEAR(half.w, std::cos(3.14159265f / 8.0f), 1e-5f);
    // The shortest path must flip a negated end quaternion.
    const Quat neg{-b.x, -b.y, -b.z, -b.w};
    const Quat half2 = quat_slerp(a, neg, 0.5f);
    const float dot = half.x * half2.x + half.y * half2.y + half.z * half2.z + half.w * half2.w;
    CHECK_NEAR(std::fabs(dot), 1.0f, 1e-4f);
    // Clamped at the endpoints.
    const Quat end = quat_slerp(a, b, 2.0f);
    CHECK_NEAR(std::fabs(end.z), b.z, 1e-5f);
    CHECK_NEAR(std::fabs(end.w), b.w, 1e-5f);
}

TEST(anim_transform_math) {
    BoneXform parent;
    parent.rot = decode_quat_float96no(0.0f, 0.0f, 0.70710678f);
    parent.pos = Vec3{10, 0, 0};
    BoneXform child;
    child.pos = Vec3{1, 0, 0};
    const BoneXform world = xform_mul(parent, child);
    // Child's local X is rotated 90 degrees to Y, then translated by 10 X.
    CHECK_NEAR(world.pos.x, 10.0f, 1e-5f);
    CHECK_NEAR(world.pos.y, 1.0f, 1e-5f);

    const Mat4 m = mat4_from_xform(world);
    const Vec3 p = mat4_point(m, Vec3{0, 0, 0});
    CHECK_NEAR(p.x, 10.0f, 1e-5f);
    const Mat4 inv = mat4_rigid_inverse(m);
    const Vec3 back = mat4_point(inv, p);
    CHECK_NEAR(back.x, 0.0f, 1e-5f);
    CHECK_NEAR(back.y, 0.0f, 1e-5f);
}

// --- skinning ---------------------------------------------------------------
TEST(anim_skin_vertex) {
    SkelVertex v;
    v.pos = Vec3{1, 2, 3};
    v.normal = Vec3{1, 0, 0};
    v.weight[0] = 255;
    v.bone[0] = 0;
    std::vector<Mat4> skin(1);
    skin[0].m[12] = 10.0f;  // translate +10 X
    Vec3 p, n;
    skin_vertex(v, skin, &p, &n);
    CHECK_NEAR(p.x, 11.0f, 1e-5f);
    CHECK_NEAR(p.y, 2.0f, 1e-5f);
    CHECK_NEAR(n.x, 1.0f, 1e-5f);

    // Two bones at 128/127 normalise to the same blend.
    v.weight[0] = 128;
    v.weight[1] = 127;
    v.bone[1] = 1;
    skin.resize(2);
    skin[1].m[12] = 20.0f;
    skin_vertex(v, skin, &p, &n);
    CHECK_NEAR(p.x, 1.0f + 10.0f * (128.0f / 255.0f) + 20.0f * (127.0f / 255.0f), 1e-4f);

    // No weights leaves the vertex alone.
    v.weight[0] = v.weight[1] = 0;
    skin_vertex(v, skin, &p, &n);
    CHECK_NEAR(p.x, 1.0f, 1e-6f);

    // A rotation-only skin matrix rotates the normal.
    std::vector<Mat4> rot(1);
    rot[0] = mat4_from_xform(BoneXform{decode_quat_float96no(0, 0, 0.70710678f), Vec3{0, 0, 0}});
    v.weight[0] = 255;
    v.bone[0] = 0;
    skin_vertex(v, rot, &p, &n);
    CHECK_NEAR(n.x, 0.0f, 1e-5f);
    CHECK_NEAR(n.y, 1.0f, 1e-5f);
}

// --- track sampling ---------------------------------------------------------
TEST(anim_sample_track) {
    AnimTrack t;
    t.pos = {Vec3{0, 0, 0}, Vec3{10, 0, 0}, Vec3{20, 0, 0}};
    t.rot = {decode_quat_float96no(0, 0, 0), decode_quat_float96no(0, 0, 0),
             decode_quat_float96no(0, 0, 0.70710678f)};
    Vec3 p{0, 0, 0};
    Quat q;
    // Three keys over one second: the middle of the cycle is between keys 1 and 2.
    sample_track(t, 0.5f, 1.0f, false, &p, &q);
    CHECK_NEAR(p.x, 15.0f, 1e-5f);
    // sample_track returns the local rotation, the conjugate of the stored key.
    CHECK_NEAR(q.z, -std::sin(3.14159265f / 8.0f), 1e-4f);
    CHECK_NEAR(q.w, std::cos(3.14159265f / 8.0f), 1e-4f);
    // Clamp at the end without looping; wrap with looping.
    sample_track(t, 1.5f, 1.0f, false, &p, &q);
    CHECK_NEAR(p.x, 20.0f, 1e-4f);
    sample_track(t, 1.5f, 1.0f, true, &p, &q);
    CHECK_NEAR(p.x, 15.0f, 1e-4f);
    // Single key: its value is constant.
    t.pos = {Vec3{3, 4, 5}};
    t.rot = {decode_quat_float96no(0, 0, 0)};
    sample_track(t, 0.7f, 1.0f, false, &p, &q);
    CHECK_NEAR(p.x, 3.0f, 1e-6f);
    CHECK_NEAR(q.w, 1.0f, 1e-6f);
}

// --- Vita quantisation ------------------------------------------------------
TEST(anim_quantise_track) {
    AnimTrack t;
    t.pos = {Vec3{-3, 0, 100}, Vec3{5, 1, 120}, Vec3{1, -1, 110}};
    t.rot = {decode_quat_float96no(0, 0, 0), decode_quat_float96no(0.2f, 0.1f, 0.3f)};
    const QuantisedTrack q = quantise_track(t);
    CHECK_EQ(q.pos.size(), size_t(9));
    CHECK_EQ(q.rot.size(), size_t(8));
    for (size_t i = 0; i < t.pos.size(); ++i) {
        const float x = q.pos_mins.x + (float(q.pos[i * 3]) + 32768.0f) / 65535.0f * q.pos_ranges.x;
        const float y = q.pos_mins.y + (float(q.pos[i * 3 + 1]) + 32768.0f) / 65535.0f * q.pos_ranges.y;
        const float z = q.pos_mins.z + (float(q.pos[i * 3 + 2]) + 32768.0f) / 65535.0f * q.pos_ranges.z;
        CHECK_NEAR(x, t.pos[i].x, 1e-2f);
        CHECK_NEAR(y, t.pos[i].y, 1e-2f);
        CHECK_NEAR(z, t.pos[i].z, 1e-2f);
    }
    for (size_t i = 0; i < t.rot.size(); ++i) {
        Quat r{float(q.rot[i * 4]) / 32767.0f, float(q.rot[i * 4 + 1]) / 32767.0f,
               float(q.rot[i * 4 + 2]) / 32767.0f, float(q.rot[i * 4 + 3]) / 32767.0f};
        r = quat_normalize(r);
        const float dot = r.x * t.rot[i].x + r.y * t.rot[i].y + r.z * t.rot[i].z +
                          r.w * t.rot[i].w;
        CHECK_NEAR(std::fabs(dot), 1.0f, 1e-3f);
    }
}

// --- synthetic mesh ----------------------------------------------------------
TEST(anim_skeletal_mesh_lod0) {
    // One bone, one triangle, three packed-position GPU vertices.
    std::vector<uint8_t> d;
    for (int i = 0; i < 7; ++i) put_f32(&d, 0.0f);  // bounds
    put_be32(&d, 0);                                // materials
    for (int i = 0; i < 6; ++i) put_f32(&d, 0.0f);  // MeshOrigin, RotOrigin
    put_be32(&d, 1);                                // bone count
    put_name(&d, 0, 0);
    put_be32(&d, 0);  // flags
    put_f32(&d, 0); put_f32(&d, 0); put_f32(&d, 0); put_f32(&d, 1);  // quat
    put_f32(&d, 0); put_f32(&d, 0); put_f32(&d, 0);  // pos
    put_be32(&d, 0);   // children
    put_be32(&d, 0);   // parent (self, clamped to -1)
    put_be32(&d, 0xFFFFFFFFu);  // unk
    put_be32(&d, 1);   // skeletal depth
    put_be32(&d, 1);   // LOD count
    put_be32(&d, 1);   // sections
    put_be16(&d, 0); put_be16(&d, 0); put_be32(&d, 0); put_be16(&d, 1); d.push_back(0);
    put_be32(&d, 2); put_be32(&d, 3);  // index element size, count
    put_be16(&d, 0); put_be16(&d, 1); put_be16(&d, 2);
    put_be32(&d, 0);  // used bones
    put_be32(&d, 1);  // chunks
    put_be32(&d, 0);  // FirstVertex
    put_be32(&d, 0);  // rigid count
    put_be32(&d, 0);  // soft count
    put_be32(&d, 1); put_be16(&d, 0);  // chunk bones
    put_be32(&d, 0); put_be32(&d, 0); put_be32(&d, 1);  // num rigid, num soft, max inf
    put_be32(&d, 0);  // f80
    put_be32(&d, 3);  // NumVertices
    put_be32(&d, 0);  // required bones
    for (int i = 0; i < 4; ++i) put_be32(&d, 0);  // bulk header
    put_be32(&d, 0);  // bUseFullPrecisionUVs
    put_be32(&d, 1);  // bUsePackedPosition
    put_f32(&d, 2); put_f32(&d, 2); put_f32(&d, 2);  // extension
    put_f32(&d, 0); put_f32(&d, 0); put_f32(&d, 0);  // origin
    put_be32(&d, 24);
    put_be32(&d, 3);
    const Vec3 origin{0, 0, 0}, range{2, 2, 2};
    const Vec3 positions[3] = {{0.5f, 1.0f, 1.5f}, {1.5f, 0.5f, 0.5f}, {1.0f, 1.5f, 1.0f}};
    const float uvs[3][2] = {{0.25f, 0.5f}, {0.75f, 0.25f}, {0.5f, 0.75f}};
    const size_t vertex_start = d.size();
    for (int i = 0; i < 3; ++i) {
        uint8_t n[4];
        encode_packed_normal(Vec3{0, 0, 1}, n);
        d.insert(d.end(), n, n + 4);
        encode_packed_normal(Vec3{1, 0, 0}, n);
        d.insert(d.end(), n, n + 4);
        for (int k = 0; k < 4; ++k) d.push_back(0);
        d.push_back(255); d.push_back(0); d.push_back(0); d.push_back(0);
        put_be32(&d, pack_gpu_position(positions[i].x, positions[i].y, positions[i].z, origin, range));
        put_half(&d, uvs[i][0]);
        put_half(&d, uvs[i][1]);
    }
    SkelMesh mesh;
    std::string err;
    CHECK(read_skeletal_mesh(d.data(), d.size(), 0, nullptr, nullptr, &mesh, &err));
    if (!mesh.ok) return;
    CHECK_EQ(mesh.bones.size(), size_t(1));
    CHECK_EQ(mesh.vertices.size(), size_t(3));
    CHECK_EQ(mesh.indices.size(), size_t(3));
    CHECK_EQ(mesh.sections.size(), size_t(1));
    CHECK_EQ(mesh.sections[0].index_count, uint32_t(3));
    CHECK(mesh.packed_positions);
    CHECK_NEAR(mesh.vertices[0].pos.x, 0.5f, 1e-3f);
    CHECK_NEAR(mesh.vertices[0].pos.y, 1.0f, 1e-3f);
    CHECK_NEAR(mesh.vertices[0].pos.z, 1.5f, 1e-3f);
    CHECK_NEAR(mesh.vertices[1].u, 0.75f, 1e-3f);
    CHECK_EQ(int(mesh.vertices[0].weight[0]), 255);
    // PS3 stores each basis word in the opposite order. The other fields,
    // including the two four-byte influence arrays, must remain untouched.
    for (size_t pos = vertex_start; pos < d.size(); pos += 24) {
        std::reverse(d.begin() + pos, d.begin() + pos + 4);
        std::reverse(d.begin() + pos + 4, d.begin() + pos + 8);
    }
    SkelMesh ps3;
    CHECK(read_skeletal_mesh(d.data(), d.size(), 0, nullptr, nullptr, &ps3, &err, SkelPlatform::PS3));
    CHECK_EQ(ps3.vertices.size(), mesh.vertices.size());
    if (ps3.vertices.size() == mesh.vertices.size()) {
        for (size_t i = 0; i < ps3.vertices.size(); ++i) {
            const auto& a = mesh.vertices[i];
            const auto& b = ps3.vertices[i];
            CHECK_EQ(a.normal.x, b.normal.x);
            CHECK_EQ(a.normal.y, b.normal.y);
            CHECK_EQ(a.normal.z, b.normal.z);
            CHECK_EQ(a.tangent.x, b.tangent.x);
            CHECK_EQ(a.tangent.y, b.tangent.y);
            CHECK_EQ(a.tangent.z, b.tangent.z);
            CHECK_EQ(a.pos.x, b.pos.x);
            CHECK_EQ(a.u, b.u);
            CHECK_EQ(int(a.weight[0]), int(b.weight[0]));
        }
    }
    // A truncated body is rejected instead of reading past the end.
    SkelMesh bad;
    CHECK(!read_skeletal_mesh(d.data(), d.size() - 1, 0, nullptr, nullptr, &bad, &err));
    CHECK(!bad.error.empty());
}

// --- bind pose composition ---------------------------------------------------
TEST(anim_world_deep_pose_and_matrix_columns) {
    SkelMesh mesh;
    std::vector<BoneXform> pose(1);
    skel_bind_world(mesh, &pose);
    CHECK(pose.empty());
    mesh.bones.resize(257);
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        mesh.bones[i].parent = int(i) - 1;
        mesh.bones[i].ref.pos = {1.f, -2.f, 3.f};
    }
    skel_bind_world(mesh, &pose);
    CHECK_EQ(pose.size(), mesh.bones.size());
    for (size_t i = 0; i < pose.size(); ++i) {
        const float n = float(i + 1);
        CHECK_EQ(pose[i].pos.x, n);
        CHECK_EQ(pose[i].pos.y, -2.f * n);
        CHECK_EQ(pose[i].pos.z, 3.f * n);
    }

    // Unit length, all cross products nonzero. The signs distinguish
    // columns from rows and the translated negative zero must survive.
    const BoneXform x{{.5f, .5f, .5f, .5f}, {-0.f, 3.f, -4.f}};
    const float expected[] = {0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, -0.f, 3, -4, 1};
    const Mat4 m = mat4_from_xform(x);
    CHECK(std::memcmp(m.m, expected, sizeof expected) == 0);

    const Quat zero = quat_normalize({-0.f, 0.f, 0.f, 0.f});
    const Quat identity{};
    CHECK(std::memcmp(&zero, &identity, sizeof zero) == 0);
    const Quat tiny = quat_normalize({0x1p-70f, 0.f, 0.f, 0.f});
    CHECK(std::memcmp(&tiny, &identity, sizeof tiny) == 0);
    const Quat inf = quat_normalize({INFINITY, 1.f, -1.f, 0.f});
    CHECK(std::isnan(inf.x) && inf.y == 0.f && std::signbit(inf.z));
    const Mat4 nan = mat4_from_xform({{NAN, 1.f, 0.f, 0.f}, x.pos});
    CHECK(std::isnan(nan.m[0]) && std::isnan(nan.m[10]));
    CHECK(std::signbit(nan.m[12]) && nan.m[15] == 1.f);
}

TEST(anim_bind_pose_world) {
    SkelMesh mesh;
    mesh.bones.resize(3);
    mesh.bones[0].name = "root";
    mesh.bones[0].parent = -1;
    mesh.bones[0].ref.pos = Vec3{0, 0, 10};
    mesh.bones[1].name = "child";
    mesh.bones[1].parent = 0;
    mesh.bones[1].ref.pos = Vec3{5, 0, 0};
    mesh.bones[1].ref.rot = decode_quat_float96no(0, 0, 0.70710678f);
    mesh.bones[2].name = "grandchild";
    mesh.bones[2].parent = 1;
    mesh.bones[2].ref.pos = Vec3{1, 0, 0};
    std::vector<BoneXform> world;
    skel_bind_world(mesh, &world);
    CHECK_NEAR(world[0].pos.z, 10.0f, 1e-5f);
    CHECK_NEAR(world[1].pos.x, 5.0f, 1e-5f);
    CHECK_NEAR(world[1].pos.z, 10.0f, 1e-5f);
    // The child rotates its X to Y before the grandchild offset is applied.
    CHECK_NEAR(world[2].pos.x, 5.0f, 1e-5f);
    CHECK_NEAR(world[2].pos.y, 1.0f, 1e-5f);
    CHECK_NEAR(world[2].pos.z, 10.0f, 1e-5f);
}

TEST(skin_position_only_matches_full_skin_bits) {
    std::vector<Mat4> palette(2);
    palette[0] = mat4_from_xform(BoneXform{Quat{.1f,.2f,.3f,.9f}, Vec3{4,-7,11}});
    palette[1] = mat4_from_xform(BoneXform{Quat{-.2f,.1f,.4f,.8f}, Vec3{-6,3,9}});
    SkelVertex v;
    v.pos = Vec3{12.125f,-99.25f,.000031f};
    v.normal = Vec3{.2f,-.4f,.3f};
    v.bone[0] = 0; v.bone[1] = 1; v.bone[2] = 99; v.bone[3] = 0;
    for (const auto& weights : {std::vector<uint8_t>{0,0,0,0}, {255,0,0,0},
                                {127,128,0,0}, {1,2,3,4}, {0,0,255,0}}) {
        for (int i = 0; i < 4; ++i) v.weight[i] = weights[size_t(i)];
        Vec3 full, normal;
        skin_vertex(v, palette, &full, &normal);
        const Vec3 position = skin_vertex_position(v, palette);
        CHECK(std::memcmp(&full, &position, sizeof full) == 0);
    }
}

TEST(anim_fixed48_matches_the_float96_path_bit_for_bit) {
    // The packed reader and the expanded array both use the same decoder.
    // Compare with the original Float96 reconstruction independently of both.
    const auto matches = [](uint16_t x, uint16_t y, uint16_t z) {
        const auto axis = [](uint16_t v) { return (float(v) - 32767.f) / 32767.f; };
        const auto expected = decode_quat_float96no(axis(x), axis(y), axis(z));
        const auto actual = decode_quat_fixed48no(x, y, z);
        return std::memcmp(&actual, &expected, sizeof actual) == 0;
    };
    // Include both sides of |xyz| = 1, the centre and the asymmetric high end.
    constexpr uint16_t edges[] = {0, 1, 32766, 32767, 32768, 65533, 65534, 65535};
    for (auto x : edges)
        for (auto y : edges)
            for (auto z : edges) CHECK(matches(x, y, z));
    for (unsigned seed : {0x8db23u, 0x3c617u, 0xc859au}) {
        std::mt19937 random(seed);
        int different = 0;
        for (int i = 0; i < 40960; ++i) {
            const auto x = uint16_t(random()), y = uint16_t(random()), z = uint16_t(random());
            different += !matches(x, y, z);
        }
        CHECK_EQ(different, 0);
    }
}

TEST(anim_packed_turns_read_the_same_bits) {
    std::mt19937 random(5);
    const bool whole = anim_whole_keys;
    for (const uint8_t step : {uint8_t(3), uint8_t(2)}) {
        std::vector<uint16_t> words(size_t(step) * 4096);
        for (auto& w : words) w = uint16_t(random());
        std::fill(words.begin(), words.begin() + step, uint16_t(0));
        std::fill(words.begin() + step, words.begin() + 2 * step, uint16_t(0xffff));
        QuatKeys packed, floats, pushed;
        anim_whole_keys = false;
        packed.pack(words.data(), 4096, step);
        anim_whole_keys = true;
        floats.pack(words.data(), 4096, step);
        for (size_t i = 0; i < 4096; ++i) {
            const uint16_t* w = words.data() + i * step;
            pushed.push_back(step == 3 ? decode_quat_fixed48no(w[0], w[1], w[2])
                                       : decode_quat_fixed32no(uint32_t(w[0]) | uint32_t(w[1]) << 16));
        }
        int different = 0;
        for (size_t i = 0; i < 4096; ++i) {
            const Quat a = packed[i], b = floats[i], c = pushed[i];
            different += std::memcmp(&a, &c, sizeof a) != 0 || std::memcmp(&b, &c, sizeof b) != 0;
        }
        CHECK_EQ(different, 0);
        CHECK(packed.size() == 4096 && floats.size() == 4096);
        CHECK_EQ(packed.memory(), size_t(4096) * step * 2);
        CHECK_EQ(floats.memory(), size_t(4096) * 16);
        // A key that a tool changes makes all of them whole, and leaves the others alone.
        packed.set(7, {0, 0, 0, 1});
        const Quat a = packed[8], b = pushed[8];
        CHECK(packed[7].w == 1.f && std::memcmp(&a, &b, sizeof a) == 0);
    }
    anim_whole_keys = whole;
}

// The reader of a package keeps the short form: this check is red with ME_WHOLE_KEYS=1.
TEST(anim_pc_package_keeps_its_turns_packed) {
    AnimSequenceSource source;
    source.package_version = 536;
    source.metadata.num_frames = 3;
    source.metadata.track_count = 1;
    source.metadata.rot_format = kAcfFixed48NoW;
    source.track_offsets = {0, 1, 12, 3};
    const auto word = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) source.cooked.push_back(uint8_t(v >> 8 * i)); };
    word(12 + 24 + 18 + 2, 4);
    for (int i = 0; i < 9; ++i) word(0, 4);  // the place and the range
    const uint16_t keys[] = {32767, 32767, 32767, 40000, 30000, 32767, 1000, 32767, 33000};
    for (auto k : keys) word(k, 2);
    word(0, 2);
    AnimSequence clip;
    std::string error;
    CHECK(read_anim_sequence(source, &clip, &error));
    if (!clip.ok) return;
    CHECK_EQ(clip.tracks[0].rot.size(), size_t(3));
    CHECK_EQ(clip.tracks[0].rot.memory(), sizeof keys);
    for (int i = 0; i < 3; ++i) {
        const Quat a = clip.tracks[0].rot[size_t(i)], b = decode_quat_fixed48no(keys[3*i], keys[3*i + 1], keys[3*i + 2]);
        CHECK(std::memcmp(&a, &b, sizeof a) == 0);
    }
}
