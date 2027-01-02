#include "test.h"
#include "vita/alice_file.h"
#include "vita/me_skin.h"
#include <chrono>
#include <cstdlib>
#include <cstring>
using namespace amr;
using namespace amr::vita;
TEST(skin_neon_oracle_ranges_cadence_and_invalid_influences) {
    AliceMesh mesh; mesh.vertices.resize(131); mesh.bind_normals.resize(131*4);
    std::vector<Mat4> palette(4);
    for(int b=0;b<4;++b) palette[b]=alice_actor_matrix_scaled({float(b*31),-23,48},b*2345,1.25f);
    for(size_t i=0;i<131;++i) {
        auto& v=mesh.vertices[i]; v.pos={float(i)*.13f,-17,23}; v.u=17; v.v=35;
        for(int k=0;k<4;++k) { v.bone[k]=(i+k)%6; v.weight[k]=i%5>size_t(k) ? uint8_t(17+k*37) : 0; }
        mesh.bind_normals[i*4]=165; mesh.bind_normals[i*4+1]=143; mesh.bind_normals[i*4+2]=232;
    }
    alice_prepare_skin_stream(&mesh);
    std::vector<float> rot; alice_normal_palette(palette,&rot);
    std::vector<AliceDrawVertex> scalar(131),neon(131);
    for(bool normals : {true,false,true}) {
        set_skin_impl(SkinImpl::Scalar);
        alice_skin_vertices_range(mesh,palette,rot,scalar.data(),3,130,normals);
        set_skin_impl(SkinImpl::Neon);
        alice_skin_vertices_range(mesh,palette,rot,neon.data(),3,130,normals);
        for(size_t i=0;i<scalar.size();++i) {
            CHECK_NEAR(scalar[i].x,neon[i].x,0.0001);
            CHECK_NEAR(scalar[i].y,neon[i].y,0.0001);
            CHECK_NEAR(scalar[i].z,neon[i].z,0.0001);
            CHECK(std::abs(int(scalar[i].nx)-neon[i].nx)<=1);
            CHECK(std::abs(int(scalar[i].ny)-neon[i].ny)<=1);
            CHECK(std::abs(int(scalar[i].nz)-neon[i].nz)<=1);
            CHECK(scalar[i].u==neon[i].u && scalar[i].v==neon[i].v);
            if(i<3 || i>=130) CHECK(std::memcmp(&scalar[i],&neon[i],sizeof(scalar[i]))==0);
        }
    }
    set_skin_impl(SkinImpl::Scalar);
}

TEST(me_skin_vsk_normals_and_positions_match_split_draws) {
    constexpr size_t count = 267;
    AliceMesh mesh;
    mesh.vertices.resize(count);
    mesh.bind_normals.resize(4 * count);
    mesh.bones.resize(7);
    std::vector<Mat4> palette;
    for (size_t i = 0; i < mesh.bones.size(); ++i)
        palette.push_back(alice_actor_matrix_scaled({float(i * 35), -23.f, 48.f}, int(i * 3341), 1.25f));
    for (size_t i = 0; i < count; ++i) {
        auto& v = mesh.vertices[i];
        v.pos = {float(i) * .13f, -17.f, 23.f};
        v.u = uint16_t(i);
        v.v = uint16_t(2 * i);
        for (size_t k = 0; k < 4; ++k) {
            v.bone[k] = uint8_t((i + k) % palette.size());
            v.weight[k] = k < i % 5 ? uint8_t(17 + k * 37) : 0;
        }
        mesh.bind_normals[i * 4] = i % 2 ? 165 : 128;
        mesh.bind_normals[i * 4 + 1] = i % 2 ? 143 : 128;
        mesh.bind_normals[i * 4 + 2] = i % 2 ? 232 : 255;
    }
    alice_prepare_skin_stream(&mesh);
    std::vector<float> normals;
    me_skin::normal_palette(palette, normals);
    CHECK_EQ(normals.size(), palette.size() * 9 + 1);
    std::vector<AliceDrawVertex> expected(count);
    for (auto& vertex : expected) {
        vertex.reserved = 137;
        vertex.u2 = 0x7d37;
        vertex.v2 = 0xbe40;
    }
    auto actual = expected;
    const auto previous = skin_impl();
    set_skin_impl(SkinImpl::Scalar);
    alice_skin_vertices_range(mesh, palette, normals, expected.data(), 3, count - 2);
    set_skin_impl(SkinImpl::Neon);
    const me_skin::Segment range{&mesh, &palette, &normals, actual.data(), count};
    me_skin::skin_range(range, 3, count / 2);
    me_skin::skin_range(range, count / 2, count - 2);
    set_skin_impl(previous);
    CHECK(std::memcmp(expected.data(), actual.data(), count * sizeof(AliceDrawVertex)) == 0);
}

TEST(skin_palette_and_vertex_scalar_parity) {
    std::vector<Mat4> palette;
    for (int i = 0; i < 32; ++i) {
        auto a = alice_actor_matrix_scaled({float(i * 35), -23.f, 48.f}, i * 3341, 1.25f);
        auto b = alice_actor_matrix_scaled({-17.f, float(i), 1.f}, i * 901, .7f);
        // Include non-affine inputs to exercise all four lanes.
        if (i & 1) b.m[3] = -.125f;
        Mat4 ref;
        for (int col = 0; col < 16; col += 4) {
            for (int row = 0; row < 4; ++row) {
                float sum = 0.f;
                for (int k = 0; k < 4; ++k) sum += a.m[4*k + row] * b.m[col + k];
                ref.m[col + row] = sum;
            }
        }
        palette.push_back(mat4_mul(a, b));
        CHECK(std::memcmp(ref.m, palette.back().m, sizeof ref.m) == 0);
    }
    // A subnormal product must survive even on ARMv7 (camera math).
    Mat4 tiny;
    tiny.m[0] = 0x1p-70f;
    CHECK_EQ(mat4_mul(tiny, tiny).m[0], 0x1p-140f);

    std::vector<SkelVertex> vertices(8192);
    for (size_t i = 0; i < vertices.size(); ++i) {
        auto& v = vertices[i];
        v.pos = {float(i) * .13f, -17.f, 23.f};
        v.bone[0] = uint8_t(i % 33); // Includes a missing bone.
        v.weight[0] = 255;
        if (i % 4 == 1) {
            v.weight[0] = 129;
            v.weight[1] = 126;
        } else if (i % 4 == 3) {
            v.weight[0] = 0;
            v.weight[2] = uint8_t(i / 4);
            v.weight[3] = uint8_t(i / 8);
        }
        Vec3 expected, normal;
        skin_vertex(v, palette, &expected, &normal);
        const auto actual = skin_vertex_position(v, palette);
        CHECK(std::memcmp(&actual, &expected, sizeof actual) == 0);
    }
    if (!std::getenv("ME_SKIN_BENCH")) return;
    constexpr int repeats = 1024;
    float checksum = 0.f;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < repeats; ++i)
        for (const auto& v : vertices) checksum += skin_vertex_position(v, palette).x;
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("skin_vertex_position %.3f Mverts/s checksum %.9g\n",
                repeats * vertices.size() / (seconds * 1.e6), checksum);
}

#include "vita/skin_kernel.h"

TEST(me_skin_used_bones_exact_sparse_palette) {
    AliceMesh mesh;
    mesh.bones.resize(108);
    mesh.vertices.resize(127);
    mesh.bind_normals.resize(4 * mesh.vertices.size(), 128);
    for (unsigned i = 0; i < mesh.vertices.size(); ++i) {
        auto& v = mesh.vertices[i];
        v.pos = {float(i), -3.f, 42.f};
        v.bone[0] = 106;
        v.bone[1] = 7;
        v.bone[2] = 255;  // zero weight
        v.weight[0] = i % 2 ? 255 : 127;
        v.weight[1] = 255 - v.weight[0];
        mesh.bind_normals[i * 4 + 2] = 255;
    }
    mesh.collect_used_bones();
    CHECK(mesh.used_bones == std::vector<uint8_t>({0, 7, 106}));
    CHECK(alice_prepare_skin_lines(&mesh));
    SkinPalette full, sparse;
    size_t calls = 0;
    const auto matrix = [&](size_t i) {
        ++calls;
        return alice_actor_matrix_scaled({float(i * 35), -23.f, 48.f}, int(i * 3341), 1.25f);
    };
    full.build(mesh.bones.size(), matrix);
    calls = 0;
    sparse.build_used(mesh, matrix);
    CHECK_EQ(calls, size_t(3));
    std::vector<AliceDrawVertex> a(mesh.vertices.size()), b(a.size());
    skin_lines_range(mesh, full, a.data(), 0, a.size());
    skin_lines_range(mesh, sparse, b.data(), 0, b.size());
    CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0);

    std::vector<Mat4> palette;
    for (size_t i = 0; i < mesh.bones.size(); ++i) palette.push_back(matrix(i));
    std::vector<float> normals, compact(9 * palette.size() + 1, -999.f);
    me_skin::normal_palette(palette, normals);
    me_skin::normal_palette(palette, compact, &mesh.used_bones);
    CHECK_EQ(compact.size(), normals.size());
    CHECK_EQ(compact.back(), 0.f);
    CHECK_EQ(compact[9], -999.f);  // bone 1 was never read or written
    for (const auto i : mesh.used_bones)
        CHECK(!std::memcmp(&normals[9 * i], &compact[9 * i], 9 * sizeof(float)));
    alice_prepare_skin_stream(&mesh);
    alice_skin_vertices_range(mesh, palette, normals, a.data(), 0, a.size());
    alice_skin_vertices_range(mesh, palette, compact, b.data(), 0, b.size());
    CHECK(!std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])));
    mesh.vertices[0].weight[2] = 1;
    mesh.collect_used_bones();
    CHECK(mesh.used_bones == std::vector<uint8_t>({0, 7, 106}));
}
