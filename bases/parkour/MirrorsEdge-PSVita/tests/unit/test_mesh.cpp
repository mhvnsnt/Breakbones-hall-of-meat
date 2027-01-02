// Render-geometry decoder tests on synthetic cooked data: half floats, packed
// normals, big-endian float positions, a hand-built LOD0 stream and a hand-built
// BSP model. The real package probe is amr_meshes.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>

#include "core/mesh.h"
#include "core/linker.h"
#include "pkg_builder.h"
#include "temp_dir.h"
#include "test.h"

using namespace amr;

namespace {

struct Buf {
    std::vector<uint8_t> d;
    size_t i32(int32_t v) {
        const size_t at = d.size();
        d.push_back(uint8_t(uint32_t(v) >> 24));
        d.push_back(uint8_t(uint32_t(v) >> 16));
        d.push_back(uint8_t(uint32_t(v) >> 8));
        d.push_back(uint8_t(uint32_t(v)));
        return at;
    }
    size_t f32(float f) {
        uint32_t u;
        std::memcpy(&u, &f, 4);
        return i32(int32_t(u));
    }
    size_t u16(uint16_t v) {
        const size_t at = d.size();
        d.push_back(uint8_t(v >> 8));
        d.push_back(uint8_t(v));
        return at;
    }
    void raw(const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        d.insert(d.end(), b, b + n);
    }
    void zeros(size_t n) { d.resize(d.size() + n, 0); }
};

void write_uv_item(Buf* b, float u, float v, float u2, float v2, const Vec3& normal) {
    uint8_t packed[4];
    encode_packed_normal(normal, packed);
    uint8_t tangent[4];
    encode_packed_normal(Vec3{1, 0, 0}, tangent);
    b->raw(tangent, 4);
    b->raw(packed, 4);
    b->u16(float_to_half(u));
    b->u16(float_to_half(v));
    b->u16(float_to_half(u2));
    b->u16(float_to_half(v2));
}

void write_platform(Buf& buf, int groups) {
    buf.d.push_back(groups ? 1 : 0);
    if (!groups) return;
    for (int i = 0; i < 8; ++i) {
        buf.i32(groups);
        buf.zeros(size_t(groups) * (i < 2 ? 4 : 2));
    }
}

std::vector<uint8_t> make_lod0(int32_t first_material = 0, bool empty = false, int groups = 0) {
    Buf b;
    b.i32(1);   // LOD count
    b.i32(0);   // FByteBulkData flags
    b.i32(0);
    b.i32(0);
    b.i32(0);
    b.i32(empty ? 0 : 1);   // sections
    if (!empty) {
        b.i32(first_material);
        b.i32(1);
        b.i32(1);
        b.i32(1);
        b.i32(0);   // FirstIndex
        b.i32(groups ? 2 : 1);   // NumFaces, including the PS3 pad
        b.i32(0);
        b.i32(2);
        b.i32(3);   // MaterialIndex is independent of the array ordinal.
        b.i32(0);   // f30 ranges
        write_platform(b, groups);
    }
    b.i32(12);  // vertex size
    b.i32(3);   // num verts
    b.i32(12);  // bulk elem
    b.i32(3);
    b.f32(10.0f); b.f32(20.0f); b.f32(30.0f);
    b.f32(11.0f); b.f32(21.0f); b.f32(31.0f);
    b.f32(12.0f); b.f32(22.0f); b.f32(32.0f);
    b.i32(2);   // tex coords
    b.i32(16);  // item size
    b.i32(3);   // num verts
    b.i32(0);   // half precision
    b.i32(16);
    b.i32(3);
    write_uv_item(&b, 0.25f, 0.5f, -1.0f, 2.0f, Vec3{0, 0, 1});
    write_uv_item(&b, 0.75f, 0.125f, 1.0f, 0.0f, Vec3{0, 1, 0});
    write_uv_item(&b, 0.0f, 1.0f, 0.5f, 0.5f, Vec3{1, 0, 0});
    if (groups) {
        for (size_t i = b.d.size() - 3 * 16; i < b.d.size(); i += 16) {
            for (size_t j : {i, i + 4}) {
                std::swap(b.d[j], b.d[j + 3]);
                std::swap(b.d[j + 1], b.d[j + 2]);
            }
        }
    }
    b.i32(0);   // colour item size
    b.i32(0);   // colour verts
    b.i32(3);   // LOD NumVerts
    b.i32(2);   // index revision
    b.i32(groups ? 6 : 3);   // index count
    b.u16(0);
    b.u16(1);
    b.u16(2);
    if (groups) { b.u16(2); b.u16(2); b.u16(1); }
    return b.d;
}

// `drop`: distance of the texture base below the triangle.
std::vector<uint8_t> make_bsp(float drop = 0) {
    Buf b;
    b.zeros(28);  // bounds
    b.i32(12); b.i32(2);  // vectors: U=(0,1,0), V=(0,0,1)
    b.f32(0); b.f32(1); b.f32(0);
    b.f32(0); b.f32(0); b.f32(1);
    b.i32(12); b.i32(4);  // points
    b.f32(10); b.f32(0); b.f32(0);
    b.f32(10); b.f32(10); b.f32(0);
    b.f32(10); b.f32(0); b.f32(10);
    b.f32(10); b.f32(0); b.f32(-drop);
    b.i32(64); b.i32(1);  // nodes
    {
        // node 0: plane x=10, iVertPool=0, iSurf=0, 3 vertices.
        size_t at = b.d.size();
        b.f32(1); b.f32(0); b.f32(0); b.f32(10);
        b.i32(0);   // iVertPool
        b.i32(0);   // iSurf
        b.i32(0);   // iVertexIndex
        b.u16(0); b.u16(0);  // component indices
        b.i32(0);   // component element index
        b.i32(-1); b.i32(-1); b.i32(-1);
        b.i32(0);   // collision bound
        b.d.push_back(0); b.d.push_back(0);  // zones
        b.d.push_back(3);  // NumVertices
        b.d.push_back(0);  // NodeFlags
        b.i32(-1); b.i32(-1);  // leaves
        if (b.d.size() - at != 64) std::printf("bad synthetic node size\n");
    }
    b.i32(0);   // Polys ref
    b.i32(1);   // surface count
    b.i32(0);   // material
    b.i32(0x100);  // PolyFlags: two-sided
    b.i32(3);   // base point
    b.i32(0);   // normal vector (unused: the surface stores the normal)
    b.i32(0);   // texture U vector
    b.i32(1);   // texture V vector
    b.i32(0);   // lightmap U
    b.i32(1);   // lightmap V
    b.f32(1); b.f32(0); b.f32(0);  // normal
    b.f32(10);  // plane W
    b.f32(32);  // lightmap scale
    b.i32(3); b.i32(0);
    b.i32(16); b.i32(3);  // verts pool (pVertex, iSide, shadow UV)
    for (int i = 0; i < 3; ++i) {
        b.i32(i);
        b.i32(0);
        b.f32(0); b.f32(0);
    }
    return b.d;
}

}  // namespace

TEST(mesh_half_float_values) {
    CHECK_NEAR(half_to_float(0x0000), 0.0, 1e-9);
    CHECK_NEAR(half_to_float(0x3C00), 1.0, 1e-6);
    CHECK_NEAR(half_to_float(0xBC00), -1.0, 1e-6);
    CHECK_NEAR(half_to_float(0x3800), 0.5, 1e-6);
    CHECK_NEAR(half_to_float(0x3555), 0.33325195, 1e-5);
    CHECK_NEAR(half_to_float(0xC000), -2.0, 1e-6);
    CHECK_EQ(float_to_half(1.0f), uint16_t(0x3C00));
    CHECK_EQ(float_to_half(-0.5f), uint16_t(0xB800));
    CHECK_EQ(float_to_half(0.0f), uint16_t(0x0000));
    CHECK_NEAR(half_to_float(float_to_half(0.33325f)), 0.33325, 4e-4);
}

TEST(mesh_packed_normal_bytes) {
    // Console order: byte 3 = x, byte 2 = y, byte 1 = z; 0x80 maps to 0.
    const uint8_t plus_z[4] = {0xFF, 0xFF, 0x80, 0x80};
    const Vec3 n = decode_packed_normal(plus_z);
    CHECK_NEAR(n.x, 0.0, 0.01);
    CHECK_NEAR(n.y, 0.0, 0.01);
    CHECK_NEAR(n.z, 1.0, 0.01);
    const uint8_t plus_x[4] = {0xFF, 0x80, 0x80, 0xFF};
    const Vec3 nx = decode_packed_normal(plus_x);
    CHECK_NEAR(nx.x, 1.0, 0.01);
    CHECK_NEAR(nx.y, 0.0, 0.01);
    CHECK_NEAR(nx.z, 0.0, 0.01);
    uint8_t packed[4];
    encode_packed_normal(Vec3{-1, 0, 0}, packed);
    const Vec3 back = decode_packed_normal(packed);
    CHECK_NEAR(back.x, -1.0, 0.01);
    CHECK_NEAR(back.y, 0.0, 0.01);
    CHECK_NEAR(back.z, 0.0, 0.01);
}

TEST(mesh_position_and_uv_decoders) {
    const uint8_t pos[12] = {0x41, 0x20, 0x00, 0x00, 0xC2, 0x20, 0x00, 0x00, 0x42, 0x70, 0x00,
                             0x00};
    const Vec3 p = decode_position_f32(pos);
    CHECK_NEAR(p.x, 10.0, 1e-5);
    CHECK_NEAR(p.y, -40.0, 1e-5);
    CHECK_NEAR(p.z, 60.0, 1e-5);
    const uint8_t uv[4] = {0x3C, 0x00, 0xB8, 0x00};
    float u = 0, v = 0;
    decode_uv_half2(uv, &u, &v);
    CHECK_NEAR(u, 1.0, 1e-6);
    CHECK_NEAR(v, -0.5, 1e-6);
    const uint8_t uvf[8] = {0x3F, 0x00, 0x00, 0x00, 0x3F, 0x80, 0x00, 0x00};
    decode_uv_float2(uvf, &u, &v);
    CHECK_NEAR(u, 0.5, 1e-6);
    CHECK_NEAR(v, 1.0, 1e-6);
}

TEST(mesh_ps3_sections_reach_positions_for_odd_and_even_group_counts) {
    for (int groups : {1, 2, 5}) {
        const auto bytes = make_lod0(7, false, groups);
        RenderMesh mesh;
        std::string error;
        CHECK(read_static_mesh_lod0(bytes.data(), bytes.size(), 0, nullptr, nullptr, &mesh, &error));
        CHECK(mesh.ok && mesh.vertices.size() == 3 && mesh.indices.size() == 3);
        if (mesh.ok && !mesh.vertices.empty()) {
            const auto& v = mesh.vertices[0];
            CHECK_NEAR(v.pos.x, 10.0, 1e-5);
            CHECK_NEAR(v.normal.z, 1.0, 0.01);
            CHECK_NEAR(v.tangent.x, 1.0, 0.01);
            CHECK_NEAR(v.u, 0.25, 1e-5);
            CHECK_NEAR(v.v2, 2.0, 1e-5);
        }
    }
}

TEST(mesh_platform_rejects_bad_counts_flags_and_truncation) {
    Buf tail;
    tail.i32(1);
    tail.zeros(8);
    write_platform(tail, 1);
    for (size_t size = 0; size < tail.d.size(); ++size) {
        size_t pos = 0;
        CHECK(!skip_mesh_section_tail(tail.d.data(), size, pos));
    }
    size_t pos = 0;
    CHECK(skip_mesh_section_tail(tail.d.data(), tail.d.size(), pos));
    CHECK_EQ(pos, tail.d.size());
    for (size_t i : {0, 12, 13, 24}) {
        auto broken = tail.d;
        broken[i] = 0xff; // range count, flag, negative or mismatched array count
        pos = 0;
        CHECK(!skip_mesh_section_tail(broken.data(), broken.size(), pos));
    }
}

TEST(mesh_lod0_synthetic_parse) {
    const std::vector<uint8_t> bytes = make_lod0();
    RenderMesh mesh;
    std::string error;
    CHECK(read_static_mesh_lod0(bytes.data(), bytes.size(), 0, nullptr, nullptr, &mesh, &error));
    CHECK(mesh.ok);
    CHECK_EQ(mesh.vertices.size(), size_t(3));
    CHECK_EQ(mesh.indices.size(), size_t(3));
    CHECK_EQ(mesh.sections.size(), size_t(1));
    CHECK_EQ(mesh.num_tex_coords, uint32_t(2));
    CHECK(!mesh.full_precision_uvs);
    CHECK_NEAR(mesh.vertices[0].pos.x, 10.0, 1e-5);
    CHECK_NEAR(mesh.vertices[1].pos.y, 21.0, 1e-5);
    CHECK_NEAR(mesh.vertices[2].pos.z, 32.0, 1e-5);
    CHECK_NEAR(mesh.vertices[0].u, 0.25, 1e-4);
    CHECK_NEAR(mesh.vertices[0].v, 0.5, 1e-4);
    CHECK_NEAR(mesh.vertices[0].u2, -1.0, 1e-4);
    CHECK_NEAR(mesh.vertices[0].v2, 2.0, 1e-4);
    CHECK_NEAR(mesh.vertices[1].normal.y, 1.0, 0.02);
    CHECK_NEAR(mesh.vertices[2].normal.x, 1.0, 0.02);
    CHECK_EQ(mesh.indices[0], uint32_t(0));
    CHECK_EQ(mesh.indices[1], uint32_t(1));
    CHECK_EQ(mesh.indices[2], uint32_t(2));
    CHECK_EQ(mesh.sections[0].index_count, uint32_t(3));
}

TEST(mesh_pc_plaza_four_lods_and_duplicated_half_nan) {
    std::vector<uint8_t> bytes;
    auto word = [&](uint32_t x) {
        for (int i = 0; i < 4; ++i) bytes.push_back(uint8_t(x >> (8 * i)));
    };
    // Empty v536/43 package to select the little-endian decoder.
    word(kPackageTag);
    word(536 | (43 << 16));
    bytes.resize(92, 0);
    std::string why;
    auto pkg = Package::load("Plaza", std::move(bytes), &why);
    CHECK(pkg);
    if (!pkg) return;
    bytes.clear();
    word(4);
    bytes.resize(20, 0);  // empty raw triangle bulk
    word(1);
    for (auto x : {0, 1, 1, 1, 0, 1, 0, 2, 0, 0}) word(x);
    for (auto x : {12, 6, 12, 6}) word(x);
    bytes.resize(bytes.size() + 6 * 12, 0);
    const size_t header = bytes.size();
    for (auto x : {2, 20, 6, 0, 20, 6}) word(x);
    const size_t pair = bytes.size() + 16;
    for (int i = 0; i < 6; ++i) {
        word(0); word(0); word(0xffffffff);
        word(0x38bd38a4);
        word(i % 3 == 0 ? 0xfe1bf05d : 0);
    }
    for (auto x : {4, 6, 4, 6}) word(x);
    bytes.resize(bytes.size() + 6 * 4, 0);
    word(3); word(2); word(3);
    bytes.insert(bytes.end(), {0, 0, 1, 0, 2, 0});
    word(4);  // cooked LODInfo count
    bytes.resize(bytes.size() + 16, 0);
    RenderMesh mesh;
    auto decode = [&] {
        return read_static_mesh_lod0(bytes.data(), bytes.size(), 0, pkg.get(), nullptr, &mesh, &why);
    };
    CHECK(decode());
    if (!mesh.ok) return;
    CHECK_EQ(mesh.vertices[0].u2, -8936.f);
    CHECK_EQ(mesh.vertices[0].v2, 0.f);
    CHECK_EQ(mesh.vertices[0].v, half_to_float(0x38bd));
    auto reject = [&](size_t at, uint8_t x) {
        const auto old = bytes[at];
        bytes[at] = x;
        CHECK(!decode());
        CHECK(!mesh.ok);
        bytes[at] = old;
    };
    reject(0, 0);
    reject(0, 3);              // mismatched LODInfo
    reject(0, 5);
    reject(4, 1);              // nonempty bulk flags
    reject(header + 4, 24);   // wrong attribute stride
    reject(header + 12, 1);   // full precision with half stride
    reject(pair + 2, 0x1c);   // mismatched duplicate
    reject(pair - 1, 0xfe);   // non-finite UV0
    CHECK(!read_static_mesh_lod0(bytes.data(), bytes.size() - 21, 0, pkg.get(), nullptr,
                                 &mesh, &why));
    const size_t duplicate = pair + 3 * 20;
    bytes[pair + 2] = bytes[duplicate + 2] = 0;
    bytes[pair + 3] = bytes[duplicate + 3] = 0xfc;
    CHECK(!decode());         // even duplicated infinity is invalid
}

TEST(mesh_lod0_rejects_truncated_stream) {
    std::vector<uint8_t> bytes = make_lod0();
    bytes.resize(bytes.size() - 4);
    RenderMesh mesh;
    std::string error;
    CHECK(!read_static_mesh_lod0(bytes.data(), bytes.size(), 0, nullptr, nullptr, &mesh, &error));
    CHECK(!mesh.ok);
    CHECK(!error.empty());
}

TEST(mesh_tv0038_uses_first_element_of_lod0_only_when_lod_info_exists) {
    const auto cook = [](int32_t info_count, int32_t first_material, bool empty) {
        Buf stream;
        stream.i32(2);
        for (const auto& model : {make_lod0(first_material, empty), make_lod0(35)}) {
            stream.raw(model.data() + 4, model.size() - 4);
            stream.i32(2);  // wireframe stride
            stream.i32(0);
        }
        stream.i32(info_count);
        return stream.d;
    };
    const auto material_ref = [&](int32_t lod_info, int32_t material, bool empty) {
        const auto stream = cook(lod_info, material, empty);
        return read_static_mesh_first_material_ref(stream.data(), stream.size(), 0);
    };
    CHECK_EQ(material_ref(0, 27, false), 0);
    CHECK_EQ(material_ref(2, 27, false), 27);
    CHECK_EQ(material_ref(2, 27, true), 0);
    CHECK_EQ(material_ref(2, 0, false), 0);
}
TEST(mesh_bsp_uv_from_vectors) {
    float u = 0, v = 0;
    bsp_surface_uv(Vec3{10, 10, 10}, Vec3{10, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}, 128.0f, &u,
                   &v);
    CHECK_NEAR(u, 10.0 / 128.0, 1e-6);
    CHECK_NEAR(v, 10.0 / 128.0, 1e-6);
}

TEST(mesh_bsp_synthetic_parse) {
    const std::vector<uint8_t> bytes = make_bsp();
    BspMesh bsp;
    std::string error;
    CHECK(read_bsp_model(bytes.data(), bytes.size(), 0, nullptr, nullptr, &bsp, &error));
    CHECK(bsp.ok);
    CHECK_EQ(bsp.nodes, size_t(1));
    CHECK_EQ(bsp.surfaces, size_t(1));
    CHECK_EQ(bsp.triangles, size_t(1));
    CHECK_EQ(bsp.vertices.size(), size_t(3));
    CHECK_EQ(bsp.indices.size(), size_t(3));
    CHECK_EQ(bsp.draws.size(), size_t(1));
    CHECK(bsp.draws[0].poly_flags == 0x100);
    CHECK_EQ(bsp.draws[0].index_count, uint32_t(3));
    CHECK_NEAR(bsp.vertices[0].pos.x, 10.0, 1e-5);
    CHECK_NEAR(bsp.vertices[1].pos.y, 10.0, 1e-5);
    CHECK_NEAR(bsp.vertices[2].pos.z, 10.0, 1e-5);
    // Base is at vertex 0; U is +Y and V is +Z, both divided by 128.
    CHECK_NEAR(bsp.vertices[0].u, 0.0, 1e-6);
    CHECK_NEAR(bsp.vertices[1].u, 10.0 / 128.0, 1e-6);
    CHECK_NEAR(bsp.vertices[2].v, 10.0 / 128.0, 1e-6);
}

// A wall far from the texture base. The loader keeps the authored coordinates, so a texture that
// repeats every 5.26 units still knows where it is; the shift is a whole number of its repeats.
TEST(mesh_bsp_uv_keeps_the_phase_of_a_slow_texture) {
    const RenderVertex lead = [] { RenderVertex v{}; v.u = -7.25f; v.v = 23.5f; return v; }();
    const auto by = bsp_uv_shift(lead, 1.0f, 0.19f);
    CHECK_EQ(by[0], -8.0f);
    CHECK_EQ(by[1], 4.0f);  // 23.5 * .19 = 4.465
    const std::vector<uint8_t> bytes = make_bsp(1024.0f + 64.0f);
    BspMesh bsp;
    std::string error;
    CHECK(read_bsp_model(bytes.data(), bytes.size(), 0, nullptr, nullptr, &bsp, &error));
    if (!bsp.ok) return;
    CHECK_NEAR(bsp.vertices[0].v, 8.5, 1e-5);  // it was .5
    shift_bsp_uv(bsp);
    CHECK_NEAR(bsp.vertices[0].v, 0.5, 1e-5);
}

TEST(mesh_bsp_rejects_truncated_surface) {
    std::vector<uint8_t> bytes = make_bsp();
    bytes.resize(bytes.size() - 8);
    BspMesh bsp;
    std::string error;
    CHECK(!read_bsp_model(bytes.data(), bytes.size(), 0, nullptr, nullptr, &bsp, &error));
    CHECK(!error.empty());
}

TEST(mesh_trace_retention_reads_only_needed_ranges_and_survives_release) {
    const amrtest::TempDir tmp{"amr-trace-mesh-XXXXXX"};
    for (const int sections : {1, 2, 3}) {
        const int vertices = sections == 3 ? 32769 : 3;
        for (const bool malformed : {false, true}) {
            amrtest::PkgBuilder fixture;
            const int core = fixture.import("Core", "Package", 0, "Core");
            const int cls = fixture.import("Core", "Class", core, "Object");
            const int mesh = fixture.add_export(cls, 0, 0, "TraceMesh");
            const int setup = fixture.add_export(cls, 0, 0, "BodySetup");
            const int material = fixture.add_export(cls, 0, 0, "Material");
            auto& body = fixture.body(mesh);
            body.i32(0); // NetIndex
            fixture.put_name(body, "None");
            Buf native;
            native.zeros(28);
            native.i32(setup);
            native.i32(8); native.i32(65536); native.zeros(8 * 65536); // unused KDOP nodes
            native.i32(8); native.i32(3);
            native.u16(0); native.u16(1); native.u16(uint16_t(vertices - 1)); native.u16(1);
            native.u16(0); native.u16(uint16_t(vertices)); native.u16(2); native.u16(7); // invalid vertex
            native.u16(1); native.u16(2); native.u16(0); native.u16(0);
            native.i32(0); // InternalVersion
            native.i32(1); // LOD count
            native.zeros(16);
            native.i32(sections);
            for (int i = 0; i < sections; ++i) {
                native.i32(material); native.zeros(32);
                native.i32(malformed ? INT32_MAX : 0);
                write_platform(native, sections == 1 ? 0 : i + 1);
            }
            native.i32(12); native.i32(vertices);
            native.i32(12); native.i32(vertices); native.zeros(size_t(vertices) * 12);
            native.zeros(1024 * 1024); // unused render payload
            body.b.insert(body.b.end(), native.d.begin(), native.d.end());
            auto image = fixture.build();
            const auto path = tmp.path + "/Trace.upk";
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(image.data()), image.size());
            Linker linker;
            std::string error;
            auto streamed = Package::load_file(path, Package::Mode::kStream, &error);
            CHECK(streamed);
            if (!streamed) return;
            auto* package = streamed.get();
            linker.add_package(std::move(streamed));
            CHECK(linker.link());
            auto* object = linker.resolve(package, mesh);
            const auto before = io_counters();
            retain_static_mesh_trace_data(object);
            const auto staged = io_delta(before);
            CHECK(staged.disk_bytes > 0);
            CHECK(staged.disk_bytes < image.size() / 8);
            package->release_bytes();
            const auto released = io_counters();
            CHECK_EQ(static_mesh_trace_slots(object), malformed ? 0u : unsigned(sections));
            CHECK(static_mesh_may_use_wide_indices(object) == (malformed || vertices > 32768));
            CHECK(static_mesh_trace_body(linker, object) == (malformed ? nullptr : linker.resolve(package, setup)));
            CHECK(static_mesh_trace_slot(linker, object, 0) == (malformed ? nullptr : linker.resolve(package, material)));
            if (!malformed && sections > 1) {
                CHECK_EQ(static_mesh_trace_section(object, 0), 1);
                CHECK_EQ(static_mesh_trace_section(object, 1), 0);
                CHECK_EQ(static_mesh_trace_section(object, 2), -1);
            }
            CHECK_EQ(io_delta(released).disk_bytes, 0u);
        }
    }
}
TEST(mesh_pc_section_materials_are_looked_up_twice) {
    Object wall, roof, plug, vent;
    auto drawn = [](std::vector<RenderSection> sections) {
        me_section_materials(sections);
        std::vector<const Object*> out;
        for (const auto& s : sections) out.push_back(s.material);
        return out;
    };
    using List = std::vector<const Object*>;
    // Numbers in the order of the sections: every section keeps its own material.
    CHECK(drawn({{&wall, 0, 3, 0}, {&roof, 3, 3, 1}, {&vent, 6, 3, 2}}) == (List{&wall, &roof, &vent}));
    // A big shed of the first chapter has the numbers 0 3 1 2.
    CHECK(drawn({{&wall, 0, 3, 0}, {&roof, 3, 3, 3}, {&plug, 6, 3, 1}, {&vent, 9, 3, 2}}) == (List{&wall, &vent, &roof, &plug}));
    // A number past the list is looked for as it is. The first of two equal numbers wins.
    CHECK(drawn({{&wall, 0, 3, 7}, {&roof, 3, 3, 0}}) == (List{&wall, &wall}));
    CHECK(drawn({{&wall, 0, 3, 0}, {&roof, 3, 3, 0}}) == (List{&wall, &wall}));
}
TEST(mesh_pc_four_texture_channels) {
    std::vector<uint8_t> bytes;
    auto word = [&](uint32_t x) {
        for (int i = 0; i < 4; ++i) bytes.push_back(uint8_t(x >> (8 * i)));
    };
    word(kPackageTag);
    word(536 | (43 << 16));
    bytes.resize(92, 0);
    std::string why;
    auto pkg = Package::load("Deck", std::move(bytes), &why);
    CHECK(pkg);
    if (!pkg) return;
    for (uint32_t channels : {4u, 5u}) {
        bytes.clear();
        word(1);
        bytes.resize(20, 0);
        word(1);
        for (auto x : {0, 1, 1, 1, 0, 1, 0, 2, 0, 0}) word(x);
        for (auto x : {12, 6, 12, 6}) word(x);
        bytes.resize(bytes.size() + 6 * 12, 0);
        const uint32_t width = 12 + 4 * channels;
        for (uint32_t x : {channels, width, 6u, 0u, width, 6u}) word(x);
        for (uint32_t i = 0; i < 6; ++i) {
            word(0); word(0); word(0xffffffff);
            // U is the channel and V the vertex, in halves.
            for (uint32_t c = 0; c < channels; ++c)
                word(float_to_half(float(c)) | uint32_t(float_to_half(float(i % 3))) << 16);
        }
        for (auto x : {4, 6, 4, 6}) word(x);
        bytes.resize(bytes.size() + 6 * 4, 0);
        word(3); word(2); word(3);
        bytes.insert(bytes.end(), {0, 0, 1, 0, 2, 0});
        word(1);
        bytes.resize(bytes.size() + 16, 0);
        RenderMesh mesh;
        const bool ok = read_static_mesh_lod0(bytes.data(), bytes.size(), 0, pkg.get(), nullptr, &mesh, &why);
        CHECK_EQ(ok, channels == 4);
        if (!ok) continue;
        for (size_t i = 0; i < 3; ++i)
            for (int c = 0; c < 4; ++c)
                CHECK(mesh.uv(i, c) == (std::array<float, 2>{float(c), float(i)}));
    }
}
